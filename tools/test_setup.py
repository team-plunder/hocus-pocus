#!/usr/bin/env python3
"""Headless check for the hocus-setup configuration tool.

Drives the text-mode setup menu with the script harness: opens Select
Controller, turns Joystick/Gamepad on, returns to the main menu (screenshot),
then picks Save Settings & Exit.  Passes when the tool exits cleanly, the
screenshot is not blank, and the written HOCUS.SAV is 990 bytes with
controlMode == 1 (offset 4, after soundOn/musicOn, little-endian Uint16).

Usage: tools/test_setup.py [--binary PATH] [--shareware DIR] [--out DIR]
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
CONTROL_MODE = 4  # offset in TGameConfig (HP_DEFS.H): soundOn, musicOn, controlMode

SCRIPT = """700 key down 80
1000 key down 80
1300 key enter 80
1800 key down 80
2100 key enter 80
2500 shot {shot}
2800 key down 80
3100 key enter 80
5000 quit
"""


def ppm_is_blank(path):
    data = Path(path).read_bytes()
    idx = data.find(b"255\n")
    return idx < 0 or not any(data[idx + 4:])


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default=str(ROOT / "hocus-setup"))
    ap.add_argument("--shareware", default=str(ROOT / "shareware"))
    ap.add_argument("--out", default=None, help="keep the screenshot here")
    args = ap.parse_args()

    binary = Path(args.binary).resolve()
    shareware = Path(args.shareware).resolve()
    if not binary.exists():
        sys.exit(f"binary not found: {binary}")

    work = Path(tempfile.mkdtemp(prefix="hp-setup-"))
    out = Path(args.out) if args.out else work / "shots"
    out.mkdir(parents=True, exist_ok=True)
    data = work / "shareware"
    shutil.copytree(shareware, data)

    sav = data / "HOCUS.SAV"
    before = sav.read_bytes() if sav.exists() else b""
    before_mode = struct.unpack_from("<h", before, CONTROL_MODE)[0] if len(before) >= SAV_SIZE else None

    shot = out / "setup_main.ppm"
    script = work / "setup.script"
    script.write_text(SCRIPT.format(shot=shot))
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
               HOCUS_SCRIPT=str(script))
    r = subprocess.run([str(binary)], cwd=data, env=env, timeout=30,
                       stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)

    after = sav.read_bytes() if sav.exists() else b""
    after_mode = struct.unpack_from("<h", after, CONTROL_MODE)[0] if len(after) >= SAV_SIZE else None
    frame_ok = shot.exists() and not ppm_is_blank(shot)
    ok = (r.returncode == 0 and len(after) == SAV_SIZE and before_mode == 0
          and after_mode == 1 and frame_ok)
    digest = hashlib.md5(shot.read_bytes()).hexdigest()[:10] if shot.exists() else "-"
    print(f"setup: {'ok' if ok else 'FAIL'} rc={r.returncode} "
          f"controlMode {before_mode} -> {after_mode} sav={len(after)}B frame={digest}")

    if args.out:
        print(f"setup screenshot kept in {out}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
