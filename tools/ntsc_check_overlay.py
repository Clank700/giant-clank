#!/usr/bin/env python3
"""Level-overlay counterpart of ntsc_check.py: pairs PAL level-overlay addresses with the NTSC-U overlay of the same level by the same
masked-MIPS-window method, reading both overlays from the two disc images (read-only).

  py -3.12 -I -B tools/ntsc_check_overlay.py --pal-iso PAL.iso --ntsc-iso NTSC.iso --rac1disc <path/to/rac1disc.py> [--level 0]

The overlay is the level container's 'overlay' blob; its first dword is the load address (PAL 0x15F000, NTSC-U 0x15EF00), file offset = address - load.
"""
import argparse, importlib.util, os, re, struct, sys
sp = importlib.util.spec_from_file_location("nc", os.path.join(os.path.dirname(os.path.abspath(__file__)), "ntsc_check.py"))
nc = importlib.util.module_from_spec(sp); sys.modules["nc"] = nc; sp.loader.exec_module(nc)

def sections(raw):
    """The overlay blob is a list of sections, each a 16-byte header {dest, size, kind, entry} and its bytes."""
    off, out = 0, []
    while off + 16 <= len(raw) and len(out) < 7:
        dest, size, kind, entry = struct.unpack_from("<4I", raw, off); off += 16
        out.append((dest, raw[off:off + size])); off += size
    return out

class Ov(nc.Exe):
    """The overlay laid out as the game loads it: every section at its own dest address (gaps are zero), base = the lowest dest."""
    def __init__(self, raw, gp, base=None):
        secs = sections(raw)
        lo = min(d for d, _ in secs); hi = max(d + len(b) for d, b in secs)
        img = bytearray(hi - lo)
        for d, b in secs: img[d - lo:d - lo + len(b)] = b
        self.base = lo if base is None else base
        self.words = nc.u32s(bytes(img))
        self.gp = gp
        self.mask = self._mask_all()

def load(rac1disc, iso, level):
    s = importlib.util.spec_from_file_location("rd", rac1disc); rd = importlib.util.module_from_spec(s); s.loader.exec_module(rd)
    d = rd.Disc(iso); lv = d.level(level)
    off, size = lv["parts"]["overlay"]
    return d.read(lv["data_sector"], off, size)

# level, name, PAL address, NTSC address claimed (None: look for it)
DATA = [
    (0, "price_l0", 0x1C43B0, 0x1C40B0), (0, "dialog_l0", 0x1CA7C0, 0x1CA4C0), (0, "vendor_info_l0", 0x1C2488, 0x1C2108),
    (0, "defs_l0", 0x179BC0, 0x179AC0), (0, "selector", 0x15F674, 0x15F594), (0, "ship_request", 0x15F710, 0x15F630),
    (0, "zero_vec", 0x15F660, 0x15F580), (0, "tracked", 0x161490, None), (0, "hit_list", 0x178000, None), (0, "hit_list2", 0x178200, 0x178100),
    (0, "lights", 0x1803C0, 0x1802C0), (0, "shop_1C8C00", 0x1C8C00, None), (0, "shop_1C92F0", 0x1C92F0, None), (0, "shop_1C9C30", 0x1C9C30, None),
    (0, "wheel_table", 0x15FB78, 0x15FAC0), (0, "wheel_index", 0x15F80C, 0x15F72C), (0, "hud_pair", 0x15FA44, 0x15F96C),
    (0, "coll_hit", 0x173F40, 0x173E40), (0, "view_l0", 0x16CB40, 0x16CA40),
    (15, "l15_camera", 0x167300, 0x167280), (15, "l15_lights", 0x180940, None), (15, "glow_gate", 0x15F6B4, 0x15F5D0), (15, "smoke_tex", 0x1B29DC, None),
    (15, "tracked", 0x161490, 0x161408), (15, "zero_vec", 0x15F660, 0x15F580),
    (15, "blast_template", 0x1E2910, None), (15, "primary_pal", 0x1E2960, None), (15, "secondary_pal", 0x1E2978, None),
    (15, "owner_life", 0x16027C, None), (15, "texture_word", 0x1B29AC, None), (15, "frame_scale", 0x15EE60, 0x15ED60),
    (1, "l01_camera", 0x1672C0, 0x167240),
    (0, "camera_shake", 0x166EE0, 0x166DE0), (0, "camera_lvl", 0x166D80, 0x166C80),
]

BASES = {}   # optional overrides (pal:LEVEL:0x.. / ntsc:LEVEL:0x..); the sections give the true addresses

def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--pal-iso", required=True); ap.add_argument("--ntsc-iso", required=True); ap.add_argument("--rac1disc", required=True)
    ap.add_argument("--funcs", help="gcnames.cpp: also pair its level-overlay function rows", default="")
    ap.add_argument("--base", action="append", default=[], help="override overlay load base: pal:LEVEL:0xADDR or ntsc:LEVEL:0xADDR")
    a = ap.parse_args()
    for b in a.base:
        k, l, v = b.split(":"); BASES[(k, int(l))] = int(v, 0)
    cache = {}
    def ovs(level):
        if level not in cache:
            cache[level] = (Ov(load(a.rac1disc, a.pal_iso, level), nc.GP_PAL, BASES.get(("pal", level))), Ov(load(a.rac1disc, a.ntsc_iso, level), nc.GP_NTSC, BASES.get(("ntsc", level))))
        return cache[level]
    print("%-3s %-16s %8s %8s  refs/matches  derived NTSC       verdict" % ("lv", "item", "PAL", "claimed"))
    for lv, name, A, claim in DATA:
        pe, ne = ovs(lv)
        idx = nc.build_index(ne, 6)
        nref, nm, res = nc.check_data(pe, ne, idx, name, A, claim)
        d = ",".join("0x%X" % r + ("x%d" % res[r] if len(res) > 1 else "") for r in sorted(res)) or "-"
        top = res.most_common(1)[0] if res else None
        if not nm: v = "NO-PAIR (%d refs)" % nref
        elif claim is None: v = "PROPOSED " + d
        elif len(res) == 1 and claim in res: v = "CONFIRMED (%d sites)" % nm
        elif top and top[0] == claim and top[1] >= 0.6 * nm: v = "CONFIRMED-MAJORITY"
        else: v = "MISMATCH"
        print("%-3d %-16s %8X %8s  %3d/%-3d       %-18s %s" % (lv, name, A, "0x%X" % claim if claim else "?", nref, nm, d, v))
    if a.funcs:
        txt = open(a.funcs).read()
        for m in re.finditer(r'\{"(func_L(\d\d)_([0-9A-F]{8}))", "FUN_L\d\d_([0-9a-f]{8})"\}', txt):
            lv, p, n = int(m.group(2)), int(m.group(3), 16), int(m.group(4), 16)
            pe, ne = ovs(lv)
            idx = nc.build_index(ne, 6)
            sp_ = pe.mask[(p - pe.base) >> 2:][:48]
            hits = nc.find_window(ne, idx, sp_[:12])
            hs = [ne.base + 4 * h for h in hits]
            sn = ne.mask[(n - ne.base) >> 2:][:48]
            score = sum(1 for x, y in zip(sp_, sn) if x == y)
            v = "CONFIRMED" if hs == [n] else ("OK-among-%d" % len(hs) if n in hs else ("NOT-FOUND" if not hs else "MISMATCH %s" % ["0x%X" % h for h in hs[:3]]))
            print("L%02d %-22s -> 0x%X  score %d/48  %s" % (lv, m.group(1), n, score, v))

if __name__ == "__main__":
    main()
