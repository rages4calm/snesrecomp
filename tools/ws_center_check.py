#!/usr/bin/env python3
"""Check over save states that widescreen leaves the 4:3 picture alone.

Runs a port headless from each state with SNESRECOMP_WS_CENTER=1. The engine
then draws every widened line a second time at 4:3, from the same machine state,
and compares the middle 256 columns (runner/src/snes/ppu.h,
PpuCenterCheckEnable). This script prints one row per state and exits 1 when a
layer differs without a widescreen setting that is meant to move it.

    python tools/ws_center_check.py --exe port.exe --rom game.sfc \
        --script walk.txt --env MYPORT_WS=1 states/*.sav

--env NAME=VALUE  turn the port's widescreen on (repeatable)
--copy FILE       put a settings file in each run's fresh data folder
--allow BG3,OBJ   layers whose difference is wanted
Arguments after -- go to the port. A state whose row says "never wide" proves
nothing: the port did not widen there.
"""
import argparse
import concurrent.futures
import os
from pathlib import Path
import re
import shutil
import subprocess
import sys
import tempfile

LAYERS = ("BG1", "BG2", "BG3", "BG4", "OBJ", "mix")
SUMMARY = re.compile(r"\[ws_center\] (\d+) wide lines, (\d+) differ;(.*) frames wrong/moved")


def parse(text):
    """(wide lines, differing lines, {layer: (wrong, moved)}) or None."""
    found = SUMMARY.findall(text)
    if not found:
        return None
    lines, differ, rest = found[-1]
    layers = {name: (int(w), int(m))
              for name, w, m in re.findall(r"(\w+) (\d+)/(\d+)", rest)}
    return int(lines), int(differ), layers


def run(args, state, extra):
    with tempfile.TemporaryDirectory(prefix="ws-center-", ignore_cleanup_errors=True) as data:
        for name in args.copy:
            shutil.copy(name, data)
        env = dict(os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER="dummy",
                   SNESRECOMP_WS_CENTER="1")
        env.update(item.split("=", 1) for item in args.env)
        command = [args.exe, "--no-launcher", "--unpaced", "--rom", args.rom,
                   "--data-dir", data, "--load-state", str(state),
                   "--script", args.script, *extra]
        try:
            done = subprocess.run(command, env=env, stdin=subprocess.DEVNULL,
                                  stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                                  timeout=args.timeout, text=True, errors="replace")
        except subprocess.TimeoutExpired:
            return None, "timed out"
        notes = [l for l in done.stdout.splitlines() if l.startswith("[ws_center] frame")]
        return parse(done.stdout), "\n".join(notes[:args.show]) or f"exit code {done.returncode}"


def main(argv=None):
    argv = list(sys.argv[1:] if argv is None else argv)
    extra = []
    if "--" in argv:
        at = argv.index("--")
        argv, extra = argv[:at], argv[at + 1:]
    parser = argparse.ArgumentParser(description=__doc__,
                                     formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("states", nargs="+", type=Path)
    parser.add_argument("--exe", required=True)
    parser.add_argument("--rom", required=True)
    parser.add_argument("--script", required=True)
    parser.add_argument("--env", action="append", default=[], metavar="NAME=VALUE")
    parser.add_argument("--copy", action="append", default=[], metavar="FILE")
    parser.add_argument("--allow", default="", metavar="LAYERS")
    parser.add_argument("--jobs", type=int, default=4)
    parser.add_argument("--timeout", type=float, default=300)
    parser.add_argument("--show", type=int, default=3, help="detail lines per bad state")
    args = parser.parse_args(argv)
    if any("=" not in item for item in args.env):
        parser.error("--env wants NAME=VALUE")
    allow = {name for name in args.allow.split(",") if name}
    if allow - set(LAYERS):
        parser.error("--allow knows " + ", ".join(LAYERS))
    bad = failed = narrow = 0
    with concurrent.futures.ThreadPoolExecutor(max(args.jobs, 1)) as pool:
        results = pool.map(lambda state: run(args, state, extra), args.states)
        for state, (result, note) in zip(args.states, results):
            if result is None:
                failed += 1
                print(f"FAILED  {state.name}: {note}")
                continue
            lines, differ, layers = result
            wrong = {k: w for k, (w, _) in layers.items() if w and k not in allow}
            other = [f"{k} {w + m} frames" for k, (w, m) in layers.items()
                     if w + m and k not in wrong]
            if wrong:
                bad += 1
                print(f"WRONG   {state.name}: " +
                      ", ".join(f"{k} {w} frames" for k, w in wrong.items()))
                print(note)
            elif not lines:
                narrow += 1
                print(f"-       {state.name}: never wide")
            else:
                print(f"ok      {state.name}: {lines} lines" +
                      (f" (meant: {', '.join(other)})" if other else ""))
    print(f"{len(args.states)} states: {bad} wrong, {failed} failed, {narrow} never wide")
    return 1 if bad or failed else 0


if __name__ == "__main__":
    sys.exit(main())
