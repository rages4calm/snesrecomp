#!/usr/bin/env python3
"""Grow a port's compiled share by playing it: capture, regenerate, rebuild, repeat.

A new port compiles only what the analyzer can reach from the reset and
interrupt vectors. The interpreter runs the rest, correctly but slowly, and
Coverage Capture can record where. This runs the whole loop of
docs/COVERAGE_FEEDBACK.md for you:

  1. run the game headless with each input script, capturing;
  2. list the captures in recomp/generate.toml (historical_profiles);
  3. regenerate and rebuild;
  4. run again and report the compiled share of the game's time.

It stops after --rounds, or sooner when a round adds less than --min-gain
percentage points. The captures hold addresses and counts, no game data, and
stay in recomp/captures/, so every later regeneration keeps what was learned.

  python tools/grow_native.py --project ../MyGameSNESRecomp --rom game.sfc \\
      --script boot.txt --script walk.txt --rounds 3
"""
from __future__ import annotations

import argparse
import concurrent.futures
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
from pathlib import Path

ENGINE = Path(__file__).resolve().parent.parent
BEGIN = "# grow_native: captures (written by tools/grow_native.py)"


def share(log: str) -> dict | None:
    """The exit report's S-CPU split, from a run's stderr."""
    for line in log.splitlines():
        if '"processor":"S-CPU"' in line:
            data = json.loads(line)["snesrecomp_processor"]
            total = data["native"] + data["interpreted"] + data["idle_replayed"]
            work = data["native"] + data["interpreted"]
            return {"native": data["native"], "work": work, "total": total}
    return None


def with_profiles(recipe: str, names: list[str]) -> str:
    """generate.toml with its historical_profiles list extended by names.

    Historical, because every round's capture comes from a different build:
    `profiles` takes captures of one build only."""
    match = re.search(r"^historical_profiles\s*=\s*\[(.*?)\]", recipe, re.S | re.M)
    old = re.findall(r'"([^"]*)"', match.group(1)) if match else []
    merged = old + [n for n in names if n not in old]
    block = "historical_profiles = [\n" + "".join(f'  "{n}",\n' for n in merged) + "]"
    if match:
        return recipe[:match.start()] + block + recipe[match.end():]
    # A top-level key must come before the first table.
    table = re.search(r"^\[", recipe, re.M)
    at = table.start() if table else len(recipe)
    head = recipe[:at]
    if head and not head.endswith("\n"):
        head += "\n"
    return head + f"{BEGIN}\n{block}\n" + recipe[at:]


def find_exe(build: Path) -> Path:
    found = [p for p in list(build.glob("*SNESRecomp*")) + list(build.glob("*/*SNESRecomp*"))
             if p.is_file() and (p.suffix == ".exe" or (os.name != "nt" and os.access(p, os.X_OK)))]
    if len(found) != 1:
        sys.exit(f"grow_native: expected one game executable under {build}, found "
                 f"{len(found)}; name it with --exe")
    return found[0]


def play(exe: Path, rom: Path, script: Path, out: Path | None, seconds: int,
         load_state: Path | None) -> tuple[Path, dict | None, str]:
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER="dummy")
    if out:
        env.update(SNESRECOMP_TIER2_CAPTURE="1", SNESRECOMP_TIER2_MANIFEST=str(out),
                   SNESRECOMP_TIER2_JOURNAL=str(out.with_suffix(".jsonl")))
    # A fresh data folder each run: a save file from the last one would send
    # the script down another path.
    with tempfile.TemporaryDirectory(prefix="grow_native_", ignore_cleanup_errors=True) as data:
        args = [str(exe), "--rom", str(rom), "--data-dir", data, "--no-launcher",
                "--unpaced", "--script", str(script)]
        if load_state:
            args += ["--load-state", str(load_state)]
        try:
            done = subprocess.run(args, env=env, cwd=data, stdout=subprocess.PIPE,
                                  stderr=subprocess.STDOUT, timeout=seconds,
                                  text=True, encoding="utf-8", errors="replace")
        except subprocess.TimeoutExpired:
            return script, None, f"still running after {seconds} s; does the script end with quit?"
    result = share(done.stdout)
    if done.returncode or result is None:
        tail = "\n".join(done.stdout.splitlines()[-5:])
        return script, None, f"exit code {done.returncode}\n{tail}"
    return script, result, ""


def play_all(exe, rom, scripts, outs, args) -> tuple[float, float]:
    """Compiled share of work, and of everything with waits, over all scripts."""
    with concurrent.futures.ThreadPoolExecutor(args.jobs) as pool:
        runs = list(pool.map(lambda so: play(exe, rom, so[0], so[1], args.seconds,
                                             args.load_state), zip(scripts, outs)))
    bad = [f"{s.name}: {why}" for s, r, why in runs if r is None]
    if bad:
        sys.exit("grow_native: a run failed\n" + "\n".join(bad))
    native = sum(r["native"] for _, r, _ in runs)
    work = sum(r["work"] for _, r, _ in runs)
    total = sum(r["total"] for _, r, _ in runs)
    return 100 * native / max(work, 1), 100 * (native + total - work) / max(total, 1)


def run(step: str, command: list[str], env=None) -> None:
    done = subprocess.run(command, env=env, stdout=subprocess.PIPE, stderr=subprocess.STDOUT,
                          text=True, encoding="utf-8", errors="replace")
    if done.returncode:
        sys.exit(f"grow_native: {step} failed\n" + "\n".join(done.stdout.splitlines()[-15:]))


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__.split("\n\n")[0])
    parser.add_argument("--project", type=Path, required=True)
    parser.add_argument("--rom", type=Path, required=True)
    parser.add_argument("--script", type=Path, action="append", required=True,
                        help="input script ending in quit (--script grammar); repeatable")
    parser.add_argument("--build", type=Path, help="configured build folder (default: PROJECT/build)")
    parser.add_argument("--exe", type=Path)
    parser.add_argument("--load-state", type=Path, help="start every script from this state")
    parser.add_argument("--rounds", type=int, default=3)
    parser.add_argument("--min-gain", type=float, default=0.5,
                        help="stop when a round adds fewer percentage points (default 0.5)")
    parser.add_argument("--jobs", type=int, default=2, help="scripts run at once (default 2)")
    parser.add_argument("--seconds", type=int, default=300, help="limit per run (default 300)")
    args = parser.parse_args()

    project = args.project.resolve()
    rom = args.rom.resolve()
    scripts = [s.resolve() for s in args.script]
    args.load_state = args.load_state.resolve() if args.load_state else None
    build = (args.build or project / "build").resolve()
    recipe = project / "recomp" / "generate.toml"
    captures = project / "recomp" / "captures"
    for path in [rom, recipe, build / "CMakeCache.txt", *scripts]:
        if not path.is_file():
            sys.exit(f"grow_native: missing {path}")
    exe = (args.exe or find_exe(build)).resolve()
    captures.mkdir(exist_ok=True)
    number = 1 + max([int(m.group(1)) for p in captures.glob("*.json")
                      if (m := re.match(r"(\d+)-", p.name))], default=0)

    print(f"{'round':>7} {'compiled share of work':>24} {'...or waiting':>14} {'captures':>9}")
    before = None
    for turn in range(args.rounds + 1):
        last = turn == args.rounds
        fresh = Path(tempfile.mkdtemp(prefix="grow_native_cap_"))
        try:
            outs = [None if last else fresh / f"{number:03d}-{s.stem}.json" for s in scripts]
            work, total = play_all(exe, rom, scripts, outs, args)
            label = "start" if turn == 0 else str(turn)
            print(f"{label:>7} {work:>23.1f}% {total:>13.1f}% {len(list(captures.glob('*.json'))):>9}",
                  flush=True)
            if last or (before is not None and work - before < args.min_gain):
                break
            before = work
            names = []
            for out in outs:
                if not out.is_file():
                    sys.exit(f"grow_native: the run left no capture ({out.name})")
                shutil.move(str(out), captures / out.name)
                names.append(f"captures/{out.name}")  # relative to generate.toml
            number += 1
        finally:
            shutil.rmtree(fresh, ignore_errors=True)
        recipe.write_text(with_profiles(recipe.read_text(encoding="utf-8"), names), encoding="utf-8")
        run("generation", [sys.executable, str(ENGINE / "tools" / "regen_project.py"),
                           "--project-root", str(project), "--rom", str(rom), "--no-tests"])
        run("configure", ["cmake", "-S", str(project), "-B", str(build)])
        run("build", ["cmake", "--build", str(build), "--config", "Release", "--parallel"])


if __name__ == "__main__":
    main()
