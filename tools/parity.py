"""PAL vs NTSC-U parity harness for the Giant Clank mod (developers; needs the dev package, build-dev).
Runs each scenario headless on both discs with GC_PARITY=1 and compares, per scenario:
  * RESOLVE: every game symbol the mod asked for by name must resolve on BOTH (a NULL on either is a gap);
  * EVENTS:  every feature the mod counted (camera shake, game effects, sounds, skinned props ...): same set of events on both, none refused,
             and each ran at least once on both (counts differ with 50 vs 60 Hz, so only zero / non-zero must agree);
  * MESSAGES: the mod's own log lines, numbers masked, must be the same set (apart from known per-disc lines).
Exit code 1 on any difference.   py -3.12 tools/parity.py [--scenario NAME ...]"""
import argparse, concurrent.futures, os, re, subprocess, sys, glob, time
HERE = os.path.dirname(os.path.abspath(__file__)); REPO = os.path.dirname(HERE)
PORT = os.path.join(os.environ.get("OPENRAC_PORT_DIR", os.path.join(REPO, "../openrac/port/build/release")), "openrac-rac1-%s.exe")   # OPENRAC_PORT_DIR: the folder of the port's exes
DATA = {"pal": os.environ.get("OPENRAC_PAL_DATA", os.path.join(os.environ["USERPROFILE"], "OpenRAC/active/rac1/data")), "ntsc": os.environ.get("OPENRAC_NTSC_DATA", "")}   # the NTSC-U data folder (env OPENRAC_NTSC_DATA)
BASE = "100:4000:5,k30:8:5"
SCEN = {   # name: (level, frames, presses, extra_env)
    "novalis": (1, 3100, BASE + ",1500:2000:10,1700:8000:10,1900:4000:20,2300:2000:10,2600:8000:10", []),
    "vendor":  (1, 2600, BASE + ",1900:1000:100", []),
    "quartu":  (15, 3100, BASE + ",1150:0:300:128:0,1500:1000:6,1900:1000:6,2300:2000:10,2500:4000:20", []),   # walks away from the vendor first: Triangle there opens it
    "vendor_boxes": (1, 3200, BASE + ",1900:1000:100,2100:80:5,2250:80:5,2400:80:5,2550:80:5,2700:80:5,2850:80:5,3000:80:5",
                     ["GC_DEBUG_VENDORSHOT=1"]),
    "crates_pickup": (1, 2400, BASE + ",950:2000:25,1050:1000:15",
                      ["GC_DEBUG_CRATES=1", "GC_DEBUG_CRATEKILL=60", "GC_DEBUG_CRATEGO=1"]),
    "explosive_crate": (15, 1600, BASE,
                        ["GC_DEBUG_CRATES=1", "GC_DEBUG_BEES=1", "GC_DEBUG_BEES_CLASS=505", "GC_DEBUG_BEES_TP=323.16,164.92,38.0,600"]),
}
KNOWN = [r"ntsc: NTSC-U .* address table in use", r"game data: ", r"^\[info\] openrac-rac1", r"frame \d+x\d+", r"drawing level", r"baked PVS", r"level \d+ native", r"beeprobe t\d+ RING entry"]
# set OPENRAC_NTSC_DATA to the NTSC-U data folder before running
# Differences that are intended and documented (docs/ntsc-static-port.md): symbol -> why
ALLOWED_SYMBOLS = {"func_00113B70": "_free_r: NTSC-U's HUD block comes from the game's _sbrk_r and is reused, never freed"}
# Timing-only event differences between 50 Hz PAL and 60 Hz NTSC-U (still fails if refused > 0 on either disc)
ALLOWED_EVENTS = {"camera_shake quartu step": "50 vs 60 Hz step-shake cadence on frame-timed runs"}
def run(disc, name):
    level, frames, press, extra = SCEN[name]
    env = dict(os.environ, OPENRAC_EXE=PORT % disc, OPENRAC_DATA=DATA[disc])
    cmd = ["node", os.path.join(REPO, "tools/run.cjs"), "par_%s_%s" % (name, disc), "--level", str(level), "--frames", str(frames), "--press", press,
           "--pkg", os.environ.get("GC_PKG", "build-dev/package/giant_clank"), "--env", "GC_OWNED=1", "--env", "GC_DEBUG_GIVE=1", "--env", "GC_DEBUG_AUTO=200", "--env", "GC_PARITY=1"]
    for kv in extra: cmd += ["--env", kv]
    if disc == "ntsc": cmd += ["--disc", "ntsc"]
    out = subprocess.run(cmd, env=env, capture_output=True, text=True, cwd=REPO).stdout
    m = re.search(r"(\S+runs\S+par_%s_%s-\d+)" % (name, disc), out)
    d = sorted(glob.glob(os.path.join(REPO, "../runs/par_%s_%s-*" % (name, disc))), key=os.path.getmtime)[-1]
    return open(os.path.join(d, "run.log"), encoding="utf-8", errors="replace").read().splitlines()
def parse(lines):
    res, ev, msgs = {}, {}, set()
    last = max((i for i, l in enumerate(lines) if "PARITY end" in l), default=-1)
    for i, l in enumerate(lines):
        mine = "[mod giant-clank]" in l
        l = re.sub(r"^\[\w+\] (\[mod giant-clank\] )?", "", l)
        m = re.match(r"PARITY resolve (\S+) (ok|NULL)", l)
        if m: res[m.group(1)] = m.group(2); continue
        m = re.match(r"PARITY event (.+) ok=(\d+) refused=(\d+)", l)
        if m: ev[m.group(1)] = (int(m.group(2)), int(m.group(3))); continue
        if not mine or l.startswith("PARITY") or any(re.search(k, l) for k in KNOWN): continue
        msgs.add(re.sub(r"0x[0-9a-fA-F]+|-?\d+(\.\d+)?", "N", l))
    return res, ev, msgs
def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--scenario", action="append")
    ap.add_argument("--jobs", type=int, default=2, help="concurrent headless runs (default 2: PAL + NTSC-U side-by-side)")
    a = ap.parse_args()
    scenarios = a.scenario or list(SCEN)
    t0 = time.monotonic()
    results = {}
    with concurrent.futures.ThreadPoolExecutor(max_workers=max(1, a.jobs)) as ex:
        futs = {ex.submit(run, disc, name): (name, disc) for name in scenarios for disc in ("pal", "ntsc")}
        for fut in concurrent.futures.as_completed(futs):
            name, disc = futs[fut]
            results[(name, disc)] = parse(fut.result())
    bad = 0
    for name in scenarios:
        pal, ntsc = results[(name, "pal")], results[(name, "ntsc")]
        for t, r in (("PAL", pal), ("NTSC", ntsc)): print("   events", t, r[1])
        print("== scenario %s: %d symbols, %d events (PAL) / %d symbols, %d events (NTSC)" % (name, len(pal[0]), len(pal[1]), len(ntsc[0]), len(ntsc[1])))
        for k in sorted(set(pal[0]) | set(ntsc[0])):
            if k in ALLOWED_SYMBOLS and "NULL" not in (pal[0].get(k), ntsc[0].get(k)): continue
            if pal[0].get(k) != ntsc[0].get(k) or "NULL" in (pal[0].get(k), ntsc[0].get(k)):
                print("  SYMBOL", k, "PAL", pal[0].get(k), "NTSC", ntsc[0].get(k)); bad += 1
        for k in sorted(set(pal[1]) | set(ntsc[1])):
            p, n = pal[1].get(k), ntsc[1].get(k)
            if k in ALLOWED_EVENTS and (p is None or not p[1]) and (n is None or not n[1]): continue
            if p is None or n is None or p[1] or n[1] or (p[0] > 0) != (n[0] > 0):
                print("  EVENT", k, "PAL", p, "NTSC", n); bad += 1
        for m in sorted(pal[2] - ntsc[2]): print("  MESSAGE only on PAL :", m[:150]); bad += 1
        for m in sorted(ntsc[2] - pal[2]): print("  MESSAGE only on NTSC:", m[:150]); bad += 1
    dt = time.monotonic() - t0
    print(("PARITY OK (%.1fs)" % dt) if not bad else ("PARITY FAILED: %d differences (%.1fs)" % (bad, dt)))
    sys.exit(1 if bad else 0)
main()
