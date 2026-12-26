#!/usr/bin/env python3
"""fp_compare.py — Axis-7 determinism check. Compares two per-frame WRAM
fingerprint dumps (debug-server `fingerprint <path> [count]`) from independent
runs of the same ROM from reset. Identical hashes on every overlapping frame =
the recompiler is bit-for-bit deterministic (which every other diff loop —
audio / PPU / cycle — silently presupposes).

Usage:  python fp_compare.py [--partial] run1.txt run2.txt
Exit 0 = identical, 1 = divergence, 2 = cannot tell. Both runs must hold the
same frames: one that stopped early proves nothing about the frames it never
reached. --partial accepts the overlap alone, for two dumps taken from live
runs at different moments.
Each dump line is "<frame> <hex64>". Only numpy-free stdlib.
"""
import sys


def load(p):
    d = {}
    for ln in open(p):
        a = ln.split()
        if len(a) == 2:
            d[int(a[0])] = a[1]
    return d


def main():
    args = sys.argv[1:]
    partial = "--partial" in args
    args = [a for a in args if a != "--partial"]
    if len(args) != 2:
        print("usage: fp_compare.py [--partial] run1.txt run2.txt"); return 2
    r1, r2 = load(args[0]), load(args[1])
    common = sorted(set(r1) & set(r2))
    if not common:
        print("no overlapping frames (capture closer in wall time)"); return 2
    mism = [f for f in common if r1[f] != r2[f]]
    print(f"run1 {min(r1)}..{max(r1)}, run2 {min(r2)}..{max(r2)}; "
          f"{len(common)} overlapping; {len(common) - len(mism)}/{len(common)} match")
    if mism:
        print("DIVERGENCES (non-deterministic!):")
        for f in mism[:20]:
            print(f"  frame {f}: {r1[f]} vs {r2[f]}")
        return 1
    only1, only2 = len(r1) - len(common), len(r2) - len(common)
    if (only1 or only2) and not partial:
        print(f"INCOMPLETE: {only1} frames only in run1, {only2} only in run2. Did one "
              "stop early? --partial accepts the overlap alone.")
        return 2
    print("DETERMINISTIC: identical WRAM fingerprint on every overlapping frame.")
    return 0


if __name__ == "__main__":
    sys.exit(main())
