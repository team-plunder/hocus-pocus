#!/usr/bin/env python3
"""Headless check for the Episode 1 level progression, finale and high-score entry.

Uses the test-only harness hook HOCUS_TEST_COLLECT=1 (HP_GAME.C) so each level
completes on its first tick.  The scripted run then walks the real code paths:
IntermissionScreen -> next level (all nine levels) -> WarpScreen -> Finale1
(both pages) -> high-score check -> EnterHighscore ("aaa") -> main menu.

Takes ~110 seconds.  Passes when the process exits cleanly, the debug log shows
levels 0..8 completing in order, the finale and high-score check, the two
finale pages render distinct frames, and HOCUS.SAV holds the new high-score
entry with its score.

Usage: tools/test_finale.py [--binary PATH] [--shareware DIR] [--out DIR]
"""
import argparse
import hashlib
import os
import re
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
SAV_SIZE = 990
HS_NAMES = 364  # TGameConfig offset of hs_names[4][5][26]
HS_SCORES = 884  # TGameConfig offset of hs_scores[4][5] (Sint32)


def ppm_is_blank(path):
    data = Path(path).read_bytes()
    idx = data.find(b"255\n")
    return idx < 0 or not any(data[idx + 4:])


def build_script(out):
    # Menu navigation uses HOCUS_BOOT_KEYS (one key per idle kbhit poll) so
    # the run does not depend on intro fade timing; only the intermission
    # and finale space presses stay on the wall-clock script.
    lines = []
    for t in range(13000, 95001, 800):
        lines.append(f"{t} key space 80")
    lines += [
        f"97000 shot {out / 'finale_p0.ppm'}",
        "98000 key pgdn 100",
        f"100000 shot {out / 'finale_p1.ppm'}",
        "101500 key esc 100",
        "103000 key a 80",
        "103500 key a 80",
        "104000 key a 80",
        "104500 key enter 100",
        f"106000 shot {out / 'main_menu.ppm'}",
        "107000 quit",
    ]
    return "\n".join(lines) + "\n"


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

    work = Path(tempfile.mkdtemp(prefix="hp-finale-"))
    out = Path(args.out) if args.out else work / "shots"
    out.mkdir(parents=True, exist_ok=True)
    data = work / "shareware"
    shutil.copytree(shareware, data)
    script = work / "finale.script"
    script.write_text(build_script(out))

    env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
               HOCUS_TEST_COLLECT="1", HOCUS_DEBUG="1", HOCUS_SCRIPT=str(script),
               HOCUS_BOOT_KEYS="enter,enter,enter,enter")
    try:
        r = subprocess.run([str(binary)], cwd=data, env=env, timeout=200,
                           stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                           text=True, errors="replace")
        log, rc = r.stdout, r.returncode
    except subprocess.TimeoutExpired:
        log, rc = "", -999

    levels = [(int(m.group(1)), int(m.group(2))) for m in
              re.finditer(r"level complete: episode=0 level=(\d+) score=(-?\d+)", log)]
    ordered = [lv for lv, _ in levels] == list(range(9))
    scores_ok = all(scores == 50000 * (lv + 1) for lv, scores in levels) if ordered else False
    finale_start = "finale start" in log
    hs = re.search(r"highscore check: pos=(\d+) score=(-?\d+)", log)
    hs_pos = int(hs.group(1)) if hs else 0
    hs_score = int(hs.group(2)) if hs else -1

    f0, f1, fm = out / "finale_p0.ppm", out / "finale_p1.ppm", out / "main_menu.ppm"
    frames_ok = (f0.exists() and f1.exists() and fm.exists()
                 and not ppm_is_blank(f0) and not ppm_is_blank(f1) and not ppm_is_blank(fm)
                 and f0.read_bytes() != f1.read_bytes())

    sav = data / "HOCUS.SAV"
    sav_ok = False
    entry = ("-", 0)
    if sav.exists():
        b = sav.read_bytes()
        if len(b) == SAV_SIZE:
            for i in range(5):
                name = b[HS_NAMES + i * 26:HS_NAMES + (i + 1) * 26].split(b"\0")[0].decode("latin-1")
                score = struct.unpack_from("<i", b, HS_SCORES + i * 4)[0]
                if name == "aaa":
                    entry = (name, score)
                    sav_ok = (score == hs_score)

    ok = (rc == 0 and ordered and scores_ok and finale_start and hs_pos >= 1
          and frames_ok and sav_ok)
    if ordered:
        print("levels complete: 0..8 ok (" + ", ".join(str(s) for _, s in levels) + ")")
    else:
        print(f"levels complete: FAIL rc={rc} got={levels}")
    print(f"finale start: {'ok' if finale_start else 'FAIL'} | pages: {'ok' if frames_ok else 'FAIL'} | "
          f"highscore pos={hs_pos} score={hs_score} entry={entry[0]}/{entry[1]} sav: {'ok' if sav_ok else 'FAIL'}")
    digest = hashlib.md5(f0.read_bytes()).hexdigest()[:10] if f0.exists() else "-"
    print(f"finale: {'ok' if ok else 'FAIL'} rc={rc} frame {digest}")
    if args.out:
        print(f"finale screenshots kept in {out}")
    else:
        shutil.rmtree(work, ignore_errors=True)
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
