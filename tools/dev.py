"""Agent/developer helper for Giant Clank mod: build, parity, deploy in one place.
Usage:
  py -3.12 tools/dev.py build [--targets dev rel android]
  py -3.12 tools/dev.py parity [--jobs 2] [--scenario NAME ...]
  py -3.12 tools/dev.py deploy [--force]
  py -3.12 tools/dev.py all [--jobs 2] [--scenario NAME ...]
"""
import argparse
import os
import shutil
import subprocess
import sys
import time

HERE = os.path.dirname(os.path.abspath(__file__))
REPO = os.path.dirname(HERE)
RAC1_ROOT = os.path.dirname(REPO)
WS_ROOT = os.path.dirname(RAC1_ROOT)

DEFAULT_PORT_DIR = os.path.join(WS_ROOT, "openrac", "port", "build", "release")
DEFAULT_PAL_DATA = os.path.join(os.path.expanduser("~"), "OpenRAC", "active", "rac1", "data")
DEFAULT_NTSC_DATA = ""
DEFAULT_CAPTURE_PKG = os.path.join(REPO, "dist", "giant_clank")
REL_PKG = os.path.join(REPO, "build-rel", "package", "giant_clank")

TARGETS = {
    "dev": ["cmake", "--build", "build-dev", "--config", "Release"],
    "rel": ["cmake", "--build", "build-rel", "--config", "Release"],
    "android": ["cmake", "--build", "build-android"],
}


def run_step(label, cmd, env=None):
    t0 = time.monotonic()
    print(f"==> {label}: {' '.join(cmd)}", flush=True)
    r = subprocess.run(cmd, cwd=REPO, env=env)
    dt = time.monotonic() - t0
    if r.returncode != 0:
        print(f"FAIL {label} (exit {r.returncode}, {dt:.1f}s)", flush=True)
        sys.exit(r.returncode)
    print(f"OK   {label} ({dt:.1f}s)", flush=True)


def cmd_build(args):
    for t in args.targets:
        run_step(f"build:{t}", TARGETS[t])


def cmd_parity(args):
    env = dict(os.environ)
    env.setdefault("OPENRAC_PORT_DIR", DEFAULT_PORT_DIR)
    if os.path.isdir(DEFAULT_PAL_DATA):
        env.setdefault("OPENRAC_PAL_DATA", DEFAULT_PAL_DATA)
    if os.path.isdir(DEFAULT_NTSC_DATA):
        env.setdefault("OPENRAC_NTSC_DATA", DEFAULT_NTSC_DATA)
    env.setdefault("GC_PKG", "build-dev/package/giant_clank")
    cmd = [sys.executable, os.path.join(HERE, "parity.py"), "--jobs", str(args.jobs)]
    for s in args.scenario or []:
        cmd += ["--scenario", s]
    run_step("parity", cmd, env=env)


def game_running():
    if os.name != "nt":
        return False
    r = subprocess.run(
        ["tasklist", "/FI", "IMAGENAME eq openrac-rac1-pal.exe", "/NH"],
        capture_output=True, text=True,
    )
    return "openrac-rac1-pal.exe" in (r.stdout or "").lower()


def cmd_deploy(args):
    if not os.path.isdir(REL_PKG):
        print(f"FAIL deploy: release package missing at {REL_PKG} (run 'dev.py build' first)")
        sys.exit(1)
    if not args.force and game_running():
        print("FAIL deploy: openrac-rac1-pal.exe is currently running (close it or pass --force)")
        sys.exit(1)
    dst = DEFAULT_CAPTURE_PKG
    if os.path.exists(dst):
        shutil.rmtree(dst)
    shutil.copytree(REL_PKG, dst)
    dll = os.path.join(dst, "lib", "windows-x86_64", "giant_clank.dll")
    size = os.path.getsize(dll) if os.path.isfile(dll) else 0
    print(f"OK   deploy -> {dst} (giant_clank.dll {size:,} bytes)", flush=True)


def main():
    ap = argparse.ArgumentParser(description="Giant Clank mod build/parity/deploy helper")
    sub = ap.add_subparsers(dest="cmd", required=True)

    p_b = sub.add_parser("build", help="Rebuild dev, release, and Android targets")
    p_b.add_argument("--targets", nargs="+", choices=list(TARGETS), default=["dev", "rel", "android"])
    p_b.set_defaults(fn=cmd_build)

    p_p = sub.add_parser("parity", help="Run PAL vs NTSC-U parity suite")
    p_p.add_argument("--jobs", type=int, default=2)
    p_p.add_argument("--scenario", action="append")
    p_p.set_defaults(fn=cmd_parity)

    p_d = sub.add_parser("deploy", help="Copy the build-rel release package to dist/giant_clank")
    p_d.add_argument("--force", action="store_true")
    p_d.set_defaults(fn=cmd_deploy)

    p_a = sub.add_parser("all", help="Build all targets, run parity, and deploy release package")
    p_a.add_argument("--targets", nargs="+", choices=list(TARGETS), default=["dev", "rel", "android"])
    p_a.add_argument("--jobs", type=int, default=2)
    p_a.add_argument("--scenario", action="append")
    p_a.add_argument("--force", action="store_true")
    p_a.set_defaults(fn=lambda a: (cmd_build(a), cmd_parity(a), cmd_deploy(a)))

    args = ap.parse_args()
    args.fn(args)


if __name__ == "__main__":
    main()
