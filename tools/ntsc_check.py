#!/usr/bin/env python3
"""Pair PAL boot-exe addresses with their NTSC-U counterparts by MIPS code signature (static, no disc needed).

Usage: py -3.12 -I -B tools/ntsc_check.py [--pal PATH] [--ntsc PATH] [--only substring]

For every data address in DATA (PAL -> claimed NTSC) the PAL boot executable's code is scanned for instructions that
reference it (gp-relative access, or lui + addiu/load/store/ori); a window of relocation-insensitive instructions (address
immediates and jump targets masked) around each reference is searched in the NTSC executable; when it matches exactly once,
the NTSC address is rebuilt from the matching instruction and compared with the claim. For every function in FUNCS the first
instructions are compared the same way (score = fraction of equal masked words at the claimed NTSC entry; plus a global unique
search).  Level-overlay addresses cannot be checked here (no level binaries); they are not listed.
Exit code 0 always; the table is the result.
"""
import os, struct, sys, argparse
from collections import defaultdict, Counter

PAL = os.environ.get("RAC1_PAL_ELF", "SCES_509.16")
NTSC = os.environ.get("RAC1_NTSC_ELF", "SCUS_971.99")
PORT_H = os.environ.get("RAC1_NTSC_VERSION_H", "rac1_version.h")
GP_PAL, GP_NTSC = 0x166D00, 0x166C00  # confirmed from the entry code below (lui/addiu gp)

# name, PAL address, NTSC address claimed (the value the mod's Disc / relocate table uses or the audit proposes)
DATA = [
    ("hero", 0x13F450, 0x13F350), ("bolts", 0x15EE98, 0x15ED98), ("ammo", 0x13D530, 0x13D428),
    ("owned", 0x13D5C8, 0x13D4C0), ("info_table", 0x1864D0, 0x1863D0), ("prices_exe", 0x1E02B0, 0x1DFFB0),
    ("fallback_text", 0x199A68, 0x199968), ("gs_arena", 0x19A4E8, 0x19A3E8), ("impure_ptr", 0x12F86C, 0x12F76C),
    ("chan_records", 0x199C60, 0x199B60), ("pause_menu", 0x1D5F70, 0x1D5BF0), ("weapon_cells", 0x1CF4A0, 0x1CF120),
    ("language", 0x15EE88, 0x15ED88), ("ship_flag_a", 0x15F6B4, 0x15F5D4), ("ship_flag_b", 0x161388, 0x161288),
    ("water_glob", 0x160134, 0x160034), ("tint_block", 0x15F430, 0x15F330), ("ratchet_hurt_pool", 0x13E650, 0x13E550),
    ("hero_moby", 0x1414D0, 0x1413D0), ("hero_yaw", 0x13F4E8, 0x13F3E8),
    ("shop_160018", 0x160018, 0x15FF18), ("shop_16001c", 0x16001C, 0x15FF1C), ("shop_160020", 0x160020, 0x15FF20),
    ("shop_160048", 0x160048, 0x15FF48), ("shop_187040", 0x187040, 0x186F40), ("shop_187390", 0x187390, 0x187290),
    ("shop_18CE00", 0x18CE00, 0x18CD00), ("shop_1B3580", 0x1B3580, 0x1B3200), ("shop_1B3E40", 0x1B3E40, 0x1B3AC0),
    ("shop_1CBE40", 0x1CBE40, 0x1CBAC0), ("blast_15EE60", 0x15EE60, 0x15ED60), ("blast_15EE64", 0x15EE64, 0x15ED64),
    ("blast_15EE6C", 0x15EE6C, 0x15ED6C), ("blast_15EE70", 0x15EE70, 0x15ED70), ("blast_1B3C80", 0x1B3C80, 0x1B3900),
    ("button_state", 0x13CC00, 0x13CB00), ("acquired", 0x13D5F0, 0x13D4E8), ("exe_1E0708", 0x1E0708, 0x1E0408),
    ("gs_cursor", 0x15EF74, 0x15EE74), ("gs_start", 0x15EF78, 0x15EE78), ("gs_base", 0x15EF8C, 0x15EE8C),
    ("ship_index", 0x13E156, 0x13E056), ("camera_pos", 0x187180, 0x187080),
    # level-0 data the boot code does not reference (checked against the NTSC decomp instead, see findings/123): no pair here
    ("wheel_table", 0x15FB78, None), ("wheel_index", 0x15F80C, None), ("wheel_15FA44", 0x15FA44, None), ("hand(hero+0x1090)", 0x1404E0, None),
]
# name, PAL entry, NTSC entry claimed (from names_ntsc.tsv / port tables / decomp)
FUNCS = [  # boot-exe functions the mod looks up (names_ntsc.tsv "US boot" evidence, port tables, NTSC decomp)
    ("_free_r", 0x113B70, 0x113B70), ("_malloc_r", 0x114920, 0x114920), ("snd_BankLoadByLoc", 0x12E060, 0x12DF20),
    ("allocate_voice_slot", 0x22EB08, 0x22D7F0), ("GetIconFrame", 0x200198, 0x1FF960),
    ("queue_animation_update", 0x1FFB38, 0x1FF308), ("set_animation_parameter", 0x1FFDA0, 0x1FF570),
    ("hud_apply", 0x1FFC48, None), ("hud_remove", 0x1FFCB0, None),
    ("scale_ticks", 0x1F9850, 0x1F96F8), ("multiply_global_factor", 0x1F9878, 0x1F96B0),
    ("fast_dec_timer", 0x1F9908, 0x1F9740), ("square_root", 0x1F9B50, 0x1F9988), ("FastVecAdd", 0x1F9BD8, 0x1F9A10),
    ("FastVecSub", 0x1F9BF0, 0x1F9A28), ("FastVecScale", 0x1F9C30, 0x1F9A68), ("vector_length_xy", 0x1F9CE8, 0x1F9B20),
    ("FastCos", 0x1F9F90, 0x1F9DC8), ("FastSin", 0x1F9FA8, 0x1F9DE0), ("truncate_float_to_s32", 0x1FA898, 0x1FA6D0),
    ("random_integer_below", 0x2140B0, 0x213260), ("random_float_between", 0x2140F8, 0x2132A8),
    ("random_angle_radians", 0x214158, 0x213308), ("random_spherical_offset", 0x2141A8, 0x213358),
    ("matrix_to_euler", 0x2153E8, 0x214598), ("blend_moby_animation", 0x213DE0, 0x212F90),
    ("set_moby_animation", 0x213D28, 0x212ED8), ("build_look_at_matrix", 0x2156E0, 0x214890),
    ("BuildSphericalOffset", 0x215C00, 0x214DB0), ("try_set_help_message", 0x215F80, 0x215130),
    ("contains_0x215570", 0x215570, 0x214720), ("create_part", 0x218928, 0x217A30), ("CreateMoby", 0x20D348, 0x20C4F8),
    ("DeleteMoby", 0x20D678, 0x20C828), ("alloc_part_slot", 0x218930, None),
]


def u32s(b):
    return struct.unpack("<%dI" % (len(b) // 4), b[: len(b) // 4 * 4])


class Exe:
    def __init__(self, path, gp):
        d = open(path, "rb").read()
        e_phoff, = struct.unpack_from("<I", d, 28)
        _, off, va, _, fs, ms, _, _ = struct.unpack_from("<8I", d, e_phoff)
        self.base, self.words = va, u32s(d[off: off + fs])
        self.gp = gp
        self.mask = self._mask_all()

    def w(self, a):
        return self.words[(a - self.base) >> 2]

    def _mask_all(self):
        out, ws = [], self.words
        lui_regs = {}  # reg -> index of the lui
        for i, x in enumerate(ws):
            op, rs, rt = x >> 26, (x >> 21) & 31, (x >> 16) & 31
            m = x
            if op in (2, 3):  # j, jal
                m = x & 0xFC000000
            elif op == 15:  # lui
                m = x & 0xFFFF0000
                lui_regs[rt] = i
            elif op in (8, 9, 12, 13, 32, 33, 35, 36, 37, 40, 41, 43, 49, 57, 55, 63, 26, 27, 30, 31, 34, 38) and (
                    rs == 28 or (rs in lui_regs and i - lui_regs[rs] <= 8)):
                m = x & 0xFFFF0000
            out.append(m)
        return out


def sx(v):
    return v - 0x10000 if v & 0x8000 else v


def refs(exe, A):
    """Return [(use_index, lui_index_or_None, imm_word)] of instructions that form exactly address A."""
    res = []
    ws = exe.words
    off = A - exe.gp
    for i, x in enumerate(ws):
        op, rs = x >> 26, (x >> 21) & 31
        if rs == 28 and -0x8000 <= off < 0x8000 and sx(x & 0xFFFF) == off and op in (8, 9, 32, 33, 35, 36, 37, 40, 41, 43, 49, 57, 55, 63, 26, 27, 34, 38, 30, 31):
            res.append((i, None))
        if op == 15:
            rt = (x >> 16) & 31
            for j in range(i + 1, min(i + 8, len(ws))):
                y = ws[j]
                yop, yrs = y >> 26, (y >> 21) & 31
                if yop == 15 and ((y >> 16) & 31) == rt:
                    break  # register reloaded
                if yrs == rt and yop in (8, 9, 13, 32, 33, 35, 36, 37, 40, 41, 43, 49, 57, 55, 63, 26, 27, 34, 38, 30, 31):
                    a = ((x & 0xFFFF) << 16) + (sx(y & 0xFFFF) if yop != 13 else (y & 0xFFFF))
                    if (a & 0xFFFFFFFF) == A:
                        res.append((j, i))
    return res


def build_index(exe, W):
    idx = defaultdict(list)
    m = exe.mask
    for i in range(0, len(m) - W):
        idx[tuple(m[i: i + 6])].append(i)
    return idx


def find_window(exe_n, idxn, sig):
    first = tuple(sig[:6])
    out = []
    for i in idxn.get(first, ()):
        if exe_n.mask[i: i + len(sig)] == sig:
            out.append(i)
    return out


def derive_ntsc(exe_n, q_use, lui_off, kind_use_word_pal):
    x = exe_n.words[q_use]
    op = x >> 26
    if lui_off is None:
        return (exe_n.gp + sx(x & 0xFFFF)) & 0xFFFFFFFF
    hi = exe_n.words[q_use - lui_off] & 0xFFFF
    return ((hi << 16) + (sx(x & 0xFFFF) if op != 13 else (x & 0xFFFF))) & 0xFFFFFFFF


def check_data(pe, ne, idxn, name, A, claim):
    results = Counter()
    nref = nmatch = 0
    for use, lui in refs(pe, A):
        nref += 1
        lo = (use - lui) if lui is not None else None
        for W in (10, 7, 5):
            seg = pe.mask[use - W: use + W + 1]
            if len(seg) < 2 * W + 1:
                continue
            hits = find_window(ne, idxn, seg)
            if len(hits) == 1:
                q = hits[0] + W
                v = derive_ntsc(ne, q, lo, None)
                results[v] += 1
                nmatch += 1
                break
    return nref, nmatch, results


def port_pairs(path):
    """RAC1_ADDR_0x<PAL>u 0x<NTSC>u pairs of the port's own NTSC table (an independent evidence source)."""
    import re
    try:
        return {int(m.group(1), 16): int(m.group(2), 16) for m in re.finditer(r"RAC1_ADDR_0x([0-9A-Fa-f]+)u\s+0x([0-9A-Fa-f]+)u", open(path).read())}
    except OSError:
        return {}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pal", default=PAL)
    ap.add_argument("--ntsc", default=NTSC)
    ap.add_argument("--only", default="")
    ap.add_argument("--func", action="append", default=[], help="NAME:PALHEX:NTSCHEX function pair to score")
    a = ap.parse_args()
    pe, ne = Exe(a.pal, GP_PAL), Exe(a.ntsc, GP_NTSC)
    # gp check: the entry code of the exe sets gp with lui/addiu (find "lui gp / addiu gp,gp" in the first 0x100 words)
    for ex, nm in ((pe, "PAL"), (ne, "NTSC")):
        for i in range(len(ex.words) - 1):
            x, y = ex.words[i], ex.words[i + 1]
            if x >> 26 == 15 and ((x >> 16) & 31) == 28 and y >> 26 == 9 and ((y >> 21) & 31) == 28 and ((y >> 16) & 31) == 28:
                print("%s gp = 0x%X (code at 0x%X)" % (nm, ((x & 0xFFFF) << 16) + sx(y & 0xFFFF), ex.base + 4 * i))
                break
    idxn = build_index(ne, 6)
    port = port_pairs(PORT_H)
    print("%-20s %8s %8s  refs/unique-matches  derived NTSC            verdict" % ("item", "PAL", "claimed"))
    for name, A, claim in DATA:
        if a.only and a.only not in name:
            continue
        nref, nm, res = check_data(pe, ne, idxn, name, A, claim)
        d = ",".join("0x%X" % r + ("x%d" % res[r] if len(res) > 1 else "") for r in sorted(res)) or "-"
        top = res.most_common(1)[0] if res else None
        if claim is None:
            v = "PROPOSED " + d if len(res) == 1 and nm else ("NO-PAIR" if not res else "AMBIGUOUS")
        elif len(res) == 1 and claim in res:
            v = "CONFIRMED (%d site%s)" % (nm, "s" if nm != 1 else "")
        elif top and top[0] == claim and top[1] >= 0.6 * nm:
            v = "CONFIRMED-MAJORITY (%d of %d sites; the rest hit a different variable at the PAL offset)" % (top[1], nm)
        elif not nm:
            v = "NO-PAIR (%d refs)" % nref
        else:
            v = "MISMATCH"
        pp = port.get(A)
        pv = "" if pp is None else ("  | port table 0x%X %s" % (pp, "AGREES" if pp == claim else "DIFFERS"))
        if pp is not None and pp == claim and not v.startswith("CONFIRMED"):
            v = "PORT-TABLE-CONFIRMED (code pairing: " + v + ")"
        print("%-20s %8X %8s  %3d/%-3d              %-22s %s%s" % (name, A, "0x%X" % claim if claim else "?", nref, nm, d, v, pv))
    print()
    print("%-26s %-9s %-9s %-9s  unique-search (first 12 masked words) in the NTSC exe" % ("function", "PAL", "claimed", "score/48"))
    for nm, p, n in FUNCS:
        N = 48
        sp = pe.mask[(p - pe.base) >> 2:][:N]
        hits = find_window(ne, idxn, sp[:12])
        hs = ["0x%X" % (ne.base + 4 * h) for h in hits[:4]]
        if n is not None:
            sn = ne.mask[(n - ne.base) >> 2:][:N]
            sc = "%d" % sum(1 for x, y in zip(sp, sn) if x == y)
            verdict = "CONFIRMED" if hs == ["0x%X" % n] else ("OK (claim is among %d matches)" % len(hits) if "0x%X" % n in hs else ("NOT-FOUND-BY-SEARCH" if not hits else "MISMATCH"))
        else:
            sc, verdict = "-", ("PROPOSED " + ",".join(hs) if hs else "NO-PAIR")
            sc, verdict = "-", ("PROPOSED " + ",".join(hs) if hs else "NO-PAIR")
        print("%-26s %-9X %-9s %-9s  %s  %s" % (nm, p, "0x%X" % n if n else "?", sc, hs, verdict))
    for spec in a.func:
        nm, p, n = spec.split(":")
        p, n = int(p, 16), int(n, 16)
        N = 48
        sp, sn = pe.mask[(p - pe.base) >> 2:][:N], ne.mask[(n - ne.base) >> 2:][:N]
        eq = sum(1 for x, y in zip(sp, sn) if x == y)
        hits = find_window(ne, idxn, sp[:12])
        print("%-24s PAL %X -> NTSC %X  score %d/%d  unique-search %s" % (nm, p, n, eq, N, ["0x%X" % (ne.base + 4 * h) for h in hits[:4]]))


if __name__ == "__main__":
    main()
