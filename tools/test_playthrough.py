#!/usr/bin/env python3
"""Headless check that Episode 1 level 1 can be cleared with ordinary input.

The game runs in lock-step mode (HOCUS_BOT=1 HOCUS_STEP=1): before every
game tick it waits for one button mask on stdin and pushes the matching
keyboard scancodes through the normal keyboard handler, exactly as if a
player were holding those keys.  tools/level1_input.txt holds the 1376-tick
input stream for a full run that collects all five crystals, avoids the
level's hazards, takes the silver key through the first locked door, then
takes the gold key and opens the second door on the way to the exit.

A run passes when five crystals have been collected, the player is alive,
and the level-complete countdown has started.  The HOCUS_TEST_COLLECT test
hook is not used.

Usage: tools/test_playthrough.py [--binary PATH] [--shareware DIR]
"""
import argparse
import os
import shutil
import struct
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MASK_FILE = ROOT / "tools" / "level1_input.txt"

SG_EPISODES = 30
SG_LEVELS = 48
SG_SKILL = 66
SG_NAMES = 84
SG_SCORES = 328
# Main menu: move to "Restore an old game", open it, pick slot 1.  These are
# delivered by HOCUS_BOOT_KEYS only when the menu is idle-waiting for input,
# so the boot does not depend on intro fade timing.
BOOT_KEYS = "down,enter,enter"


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


def read_trace(stream):
    while True:
        line = stream.readline()
        if not line:
            raise RuntimeError("game ended before the level was cleared")
        parts = line.split()
        if parts and parts[0] == "TRACE":
            return tuple(int(v) for v in parts[1:])
        raise RuntimeError(f"unexpected output from game: {line!r}")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--binary", default=str(ROOT / "hocus-pocus"))
    ap.add_argument("--shareware", default=str(ROOT / "shareware"))
    args = ap.parse_args()

    binary = Path(args.binary).resolve()
    shareware = Path(args.shareware).resolve()
    if not binary.exists():
        sys.exit(f"binary not found: {binary}")
    masks = [int(v) for v in MASK_FILE.read_text().strip().split(",")]

    work = Path(tempfile.mkdtemp(prefix="hp-playthrough-"))
    data = work / "shareware"
    try:
        shutil.copytree(shareware, data)
        (data / "HOCUS.SAV").write_bytes(make_save((shareware / "HOCUS.SAV").read_bytes(), 0))
        env = dict(os.environ, SDL_AUDIODRIVER="dummy", HOCUS_FAST="1",
                   HOCUS_TRACE="1", HOCUS_BOT="1", HOCUS_STEP="1",
                   HOCUS_BOOT_KEYS=BOOT_KEYS)
        proc = subprocess.Popen([str(binary)], cwd=data, env=env,
                                stdin=subprocess.PIPE, stderr=subprocess.PIPE,
                                stdout=subprocess.DEVNULL, text=True, bufsize=1)
        events = []
        try:
            trace = None
            crystals_seen = 0
            for tick, mask in enumerate(masks):
                proc.stdin.write(f"{mask}\n")
                proc.stdin.flush()
                trace = read_trace(proc.stderr)
                if trace[3] != crystals_seen:
                    crystals_seen = trace[3]
                    events.append((tick + 1, trace[3], trace[1], trace[2], trace[5]))
        finally:
            try:
                proc.stdin.write("quit\n")
                proc.stdin.flush()
                proc.wait(timeout=3)
            except Exception:
                proc.kill()
                proc.wait(timeout=3)

        for tick, crystal, x, y, hp in events:
            print(f"tick {tick}: crystal {crystal}/5 at ({x},{y}) hp={hp}")
        # trace: frame, x, y, crystals, total, health, jumping, jumpIndex,
        #        falling, dir, teleport, doneCountdown, deathCountdown
        ok = (trace is not None and trace[3] == 5 and trace[5] > 0
              and trace[11] > 0 and trace[12] == 0)
        if trace is not None:
            print(f"playthrough: {'ok' if ok else 'FAIL'} ticks={len(masks)} "
                  f"crystals={trace[3]}/{trace[4]} hp={trace[5]} "
                  f"pos=({trace[1]},{trace[2]}) done={trace[11]} death={trace[12]}")
        else:
            print("playthrough: FAIL (no trace)")
        return 0 if ok else 1
    finally:
        shutil.rmtree(work, ignore_errors=True)


if __name__ == "__main__":
    sys.exit(main())
