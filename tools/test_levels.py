#!/usr/bin/env python3
"""Headless check that every Episode 1 level loads, renders and accepts input.

Writes a temporary HOCUS.SAV whose first restore slot points at each level
1..9 in turn, launches the game with the scripted harness (HOCUS_FAST=1),
chooses Main menu -> Restore an old game -> slot 1, takes a screenshot,
makes the player walk right, and takes a second screenshot.  A level passes
when both frames exist and differ (the game rendered the level and the
player moved).

Usage: tools/test_levels.py [--binary PATH] [--shareware DIR] [--keep]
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

# TGameConfig offsets (packed, 990 bytes) - see HP_DEFS.H
SG_EPISODES = 30
SG_LEVELS = 48
SG_SKILL = 66
SG_NAMES = 84
SG_SCORES = 328


def make_save(base, level):
    b = bytearray(base)
    for i in range(9):
        struct.pack_into("<h", b, SG_EPISODES + 2 * i, -1)
    struct.pack_into("<h", b, SG_EPISODES, 0)          # episode 1
    struct.pack_into("<h", b, SG_LEVELS, level)        # 0-based
    struct.pack_into("<h", b, SG_SKILL, 1)             # moderate
    name = f"Level {level + 1} test".encode()
    b[SG_NAMES:SG_NAMES + 26] = name + b"\0" * (26 - len(name))
    struct.pack_into("<i", b, SG_SCORES, 1000 + level)
    return b


def ppm_is_blank(path):
    data = Path(path).read_bytes()
    # P6\n320 200\n255\n header; check pixel payload is not all black
    idx = data.find(b"255\n")
    return idx < 0 or not any(data[idx + 4:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default=str(ROOT / "hocus-pocus"))
    ap.add_argument("--shareware", default=str(ROOT / "shareware"))
    ap.add_argument("--out", default=None, help="keep screenshots here")
    args = ap.parse_args()

    binary = Path(args.binary).resolve()
    shareware = Path(args.shareware).resolve()
    if not binary.exists():
        sys.exit(f"binary not found: {binary}")
    base = (shareware / "HOCUS.SAV").read_bytes()

    work = Path(tempfile.mkdtemp(prefix="hp-levels-"))
    out = Path(args.out) if args.out else work / "shots"
    out.mkdir(parents=True, exist_ok=True)
    data = work / "shareware"
    shutil.copytree(shareware, data)

    script = """4000 key enter 100
6500 key down 100
7000 key enter 100
9500 key enter 100
13000 shot {shot}
14500 key right 700
16500 shot {play}
17000 quit
"""
    failed = 0
    for lv in range(9):
        (data / "HOCUS.SAV").write_bytes(make_save(base, lv))
        shot = out / f"level{lv + 1}.ppm"
        play = out / f"level{lv + 1}_play.ppm"
        script_path = work / "level.script"
        script_path.write_text(script.format(shot=shot, play=play))
        env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
                   HOCUS_SCRIPT=str(script_path))
        r = subprocess.run([str(binary)], cwd=data, env=env, timeout=60,
                           stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        ok = (r.returncode == 0 and shot.exists() and play.exists()
              and not ppm_is_blank(shot) and not ppm_is_blank(play)
              and shot.read_bytes() != play.read_bytes())
        h1 = hashlib.md5(shot.read_bytes()).hexdigest()[:10] if shot.exists() else "-"
        h2 = hashlib.md5(play.read_bytes()).hexdigest()[:10] if play.exists() else "-"
        print(f"level {lv + 1}: {'ok' if ok else 'FAIL'} rc={r.returncode} "
              f"frame {h1} -> {h2}")
        failed += not ok

    if args.out:
        print(f"screenshots kept in {out}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
