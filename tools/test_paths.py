#!/usr/bin/env python3
"""Regression check for long invocation paths and long APOGEECD directories.

Reproduces issue #1: running the game from a path longer than 81 characters
overflowed strbuf[82] in main() because the argv[0] basename scan did not
recognise '/', and a long APOGEECD value overflowed configPath[82].

The test copies both binaries into a >81-character nested directory, runs the
game from it with a short headless script (must reach the menu and render a
non-blank frame), and runs both tools with APOGEECD pointing at a >81-character
directory (the game must load HOCUS.SAV from there; hocus-setup must save a
modified HOCUS.SAV back there).

Usage: tools/test_paths.py [--binary-dir DIR] [--shareware DIR] [--out DIR]
"""
import argparse
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SAV_SIZE = 990
CONTROL_MODE = 4  # offset in TGameConfig (HP_DEFS.H)

SETUP_SCRIPT = """700 key down 80
1000 key down 80
1300 key enter 80
1800 key down 80
2100 key enter 80
2500 shot {shot}
2800 key down 80
3100 key enter 80
5000 quit
"""

GAME_SCRIPT = """3000 shot {shot}
4200 quit
"""


def ppm_is_blank(path):
    data = Path(path).read_bytes()
    idx = data.find(b"255\n")
    return idx < 0 or not any(data[idx + 4:])


def deep_dir(root, prefix):
    d = root / (prefix + "a" * 40) / (prefix + "b" * 40) / "x"
    d.mkdir(parents=True, exist_ok=True)
    return d


def run(cmd, cwd, env, timeout=30):
    return subprocess.run(cmd, cwd=cwd, env=env, timeout=timeout,
                          stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary-dir", default=str(ROOT))
    ap.add_argument("--shareware", default=str(ROOT / "shareware"))
    ap.add_argument("--out", default=None, help="keep screenshots here")
    args = ap.parse_args()

    bdir = Path(args.binary_dir).resolve()
    shareware = Path(args.shareware).resolve()
    game_src, setup_src = bdir / "hocus-pocus", bdir / "hocus-setup"
    for p in (game_src, setup_src):
        if not p.exists():
            sys.exit(f"binary not found: {p}")

    work = Path(tempfile.mkdtemp(prefix="hp-paths-"))
    out = Path(args.out) if args.out else work / "shots"
    out.mkdir(parents=True, exist_ok=True)

    # Binaries live under a path well over 81 characters.
    longbin = deep_dir(work, "bin")
    game = longbin / "hocus-pocus"
    setup = longbin / "hocus-setup"
    shutil.copy2(game_src, game)
    shutil.copy2(setup_src, setup)
    if len(str(game)) <= 81:
        sys.exit(f"test setup error: binary path too short ({len(str(game))})")

    # Config directory also over 81 characters.
    envdir = deep_dir(work, "cfg")
    savedir = envdir / ("c" * 30)
    savedir.mkdir(parents=True, exist_ok=True)
    if len(str(savedir / "HOCUS.SAV")) <= 81:
        sys.exit(f"test setup error: config path too short ({len(str(savedir))})")

    results = []

    # 1. game invoked by long path, config in cwd (default dir)
    data = work / "game_longpath"
    shutil.copytree(shareware, data)
    shot = out / "game_longpath.ppm"
    script = work / "game_longpath.script"
    script.write_text(GAME_SCRIPT.format(shot=shot))
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
               HOCUS_SCRIPT=str(script))
    env.pop("APOGEECD", None)
    r = run([str(game)], data, env)
    ok = r.returncode == 0 and shot.exists() and not ppm_is_blank(shot)
    results.append(("game long argv0", ok, r.returncode,
                    hashlib.md5(shot.read_bytes()).hexdigest()[:10] if shot.exists() else "-"))

    # 2. setup invoked by long path with long APOGEECD, saves HOCUS.SAV there
    shutil.copy2(shareware / "HOCUS.SAV", savedir / "HOCUS.SAV")
    before = (savedir / "HOCUS.SAV").read_bytes()
    before_mode = struct.unpack_from("<h", before, CONTROL_MODE)[0]
    shot = out / "setup_longenv.ppm"
    script = work / "setup_longenv.script"
    script.write_text(SETUP_SCRIPT.format(shot=shot))
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
               HOCUS_SCRIPT=str(script), APOGEECD=str(savedir))
    r = run([str(setup)], work / "game_longpath", env)
    after = (savedir / "HOCUS.SAV").read_bytes()
    after_mode = struct.unpack_from("<h", after, CONTROL_MODE)[0]
    ok = (r.returncode == 0 and len(after) == SAV_SIZE and before_mode == 0
          and after_mode == 1 and shot.exists() and not ppm_is_blank(shot))
    results.append(("setup long APOGEECD", ok, r.returncode,
                    hashlib.md5(shot.read_bytes()).hexdigest()[:10] if shot.exists() else "-"))

    # 3. game invoked by long path with long APOGEECD (loads config from there)
    data = work / "game_longenv"
    shutil.copytree(shareware, data)
    (data / "HOCUS.SAV").unlink()
    shot = out / "game_longenv.ppm"
    script = work / "game_longenv.script"
    script.write_text(GAME_SCRIPT.format(shot=shot))
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
               HOCUS_SCRIPT=str(script), APOGEECD=str(savedir))
    r = run([str(game)], data, env)
    ok = r.returncode == 0 and shot.exists() and not ppm_is_blank(shot)
    results.append(("game long APOGEECD", ok, r.returncode,
                    hashlib.md5(shot.read_bytes()).hexdigest()[:10] if shot.exists() else "-"))

    failed = 0
    for name, ok, rc, digest in results:
        print(f"paths: {name}: {'ok' if ok else 'FAIL'} rc={rc} frame={digest}")
        failed += not ok
    print(f"lengths: argv0={len(str(game))} chars, config={len(str(savedir / 'HOCUS.SAV'))} chars")

    if args.out:
        print(f"screenshots kept in {out}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
