#!/usr/bin/env python3
"""Reproducible release-tarball check for `make dist`.

Builds the distribution twice, asserts both tarballs have the same sha256 and
that SHA256SUMS matches, checks the archive layout (sorted members, epoch
mtimes, numeric root owner, executable binaries/tests, no object files), then
extracts the tarball and runs the headless long-path, setup and level 1
playthrough tests against the extracted binaries and shareware data.

Usage: tools/test_dist.py [--out DIR] [--keep]
"""
import argparse
import hashlib
import shutil
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent


def sha256(path):
    h = hashlib.sha256()
    with open(path, "rb") as f:
        for chunk in iter(lambda: f.read(1 << 20), b""):
            h.update(chunk)
    return h.hexdigest()


def run(cmd, cwd=ROOT):
    p = subprocess.run(cmd, cwd=str(cwd), capture_output=True, text=True, timeout=180)
    if p.returncode != 0:
        sys.stderr.write(p.stdout[-2000:] + p.stderr[-2000:])
        raise SystemExit(f"command failed ({p.returncode}): {cmd}")
    return p.stdout.strip()


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=None, help="extract tarball here for inspection")
    args = ap.parse_args()

    version = run(["make", "-s", "--no-print-directory", "print-version"])
    name = f"hocus-pocus-{version}-linux-x86_64"
    tarpath = ROOT / "dist" / f"{name}.tar.gz"
    sums = ROOT / "dist" / "SHA256SUMS"

    run(["make", "dist"])
    h1 = sha256(tarpath)
    listed = sums.read_text().strip().split()
    assert listed == [h1, tarpath.name], (listed, h1, tarpath.name)

    run(["make", "dist"])
    h2 = sha256(tarpath)
    assert h1 == h2, f"non-reproducible tarball: {h1} != {h2}"

    with tarfile.open(tarpath, "r:gz") as tf:
        members = tf.getmembers()
        names = [m.name for m in members]
        assert names == sorted(names), "tar members are not sorted"
        for m in members:
            assert m.uid == 0 and m.gid == 0, f"non-root owner on {m.name}: {m.uid}/{m.gid}"
            assert m.uname in ("", "root") and m.gname in ("", "root"), f"owner names on {m.name}"
            assert m.mtime == 0, f"non-epoch mtime on {m.name}: {m.mtime}"
            assert not m.name.endswith(".o"), f"object file in dist: {m.name}"
        by_name = {m.name: m for m in members}
        for rel in ("hocus-pocus", "hocus-setup", "COPYING", "NOTICE", "README.md",
                    "tools/test_levels.py", "tools/test_setup.py", "tools/test_paths.py",
                    "tools/test_finale.py", "tools/test_playthrough.py",
                    "tools/level1_input.txt", "shareware/HOCUS.DAT", "shareware/HOCUS.SAV",
                    "shareware/VENDOR.DOC"):
            full = f"{name}/{rel}"
            assert full in by_name, f"missing from dist: {rel}"
        for rel in ("hocus-pocus", "hocus-setup", "tools/test_levels.py",
                    "tools/test_setup.py", "tools/test_paths.py", "tools/test_finale.py",
                    "tools/test_playthrough.py"):
            mode = by_name[f"{name}/{rel}"].mode
            assert mode & 0o111, f"not executable: {rel} mode={oct(mode)}"

    if args.out:
        out = Path(args.out).resolve()
        if out.exists():
            shutil.rmtree(out)
        out.mkdir(parents=True)
    else:
        out = Path(tempfile.mkdtemp(prefix="hp-dist-"))
    with tarfile.open(tarpath, "r:gz") as tf:
        tf.extractall(out, filter="data")
    root = out / name
    for script in ("test_paths.py", "test_setup.py"):
        run([sys.executable, str(root / "tools" / script),
             "--binary-dir" if script == "test_paths.py" else "--binary",
             str(root) if script == "test_paths.py" else str(root / "hocus-setup"),
             *(["--shareware", str(root / "shareware")] if script == "test_paths.py" else []),
             "--out", str(out / (script + "-shots"))], cwd=root)
    run([sys.executable, str(root / "tools" / "test_playthrough.py"),
         "--binary", str(root / "hocus-pocus"),
         "--shareware", str(root / "shareware")], cwd=root)
    print(f"dist-check PASS {name}.tar.gz sha256={h1}")

    if not args.out:
        shutil.rmtree(out, ignore_errors=True)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
