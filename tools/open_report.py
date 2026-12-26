#!/usr/bin/env python3
"""Open a player's problem report (docs/PROBLEM_REPORTS.md).

  open_report.py REPORT.zip                            what the player wrote
  open_report.py REPORT.zip --game GAME.exe            the game at that moment
  open_report.py REPORT.zip --game GAME.exe --before   the seconds before it,
                                                       with the player's buttons
  open_report.py REPORT.zip --game GAME.exe --check    no window: pictures of
                                                       both, and whether they
                                                       match the report

The game gets a folder of its own, so your saves and settings are untouched.
--check needs --rom when the game's own folder has no rom.cfg.
"""
import argparse
import csv
import json
import os
import re
import shutil
import subprocess
import sys
import tempfile
import zipfile
from pathlib import Path

NAMES = re.compile(r"(report\.(txt|json)|picture\.png|(state|before)\.sav|inputs\.txt|settings\.txt|log\.txt"
                   r"|clip/f\d{3}\.png|game/[A-Za-z0-9._-]{1,80})")
LIMIT = 64 << 20
# The player's window and speed are not the bug; a hidden run must not have them.
HIDDEN = {("Graphics", "OutputMethod"): "SDL-Software", ("Graphics", "Renderer"): "software",
          ("Graphics", "Shader"): "", ("Graphics", "Fullscreen"): "0"}
# A path in a stranger's settings could name a server for the game to contact.
PATHS = re.compile(r"^[\\/~]|:[\\/]|\.\.")


def unpack(report: Path, folder: Path) -> dict:
    """A report comes from a stranger: only the names it can hold, no size tricks."""
    try:
        z = zipfile.ZipFile(report)
    except (OSError, zipfile.BadZipFile) as e:
        raise SystemExit(f"{report}: cannot be opened, perhaps not fully downloaded ({e})")
    with z:
        entries = z.infolist()
        if "report.json" not in z.namelist():
            raise SystemExit(f"{report}: not a problem report (no report.json)")
        for e in entries:
            if not NAMES.fullmatch(e.filename) or ".." in e.filename or e.file_size > LIMIT:
                raise SystemExit(f"{report}: unexpected entry {e.filename!r}; not opened")
        if sum(e.file_size for e in entries) > 4 * LIMIT:
            raise SystemExit(f"{report}: too large; not opened")
        for e in entries:
            to = folder / e.filename
            to.parent.mkdir(parents=True, exist_ok=True)
            to.write_bytes(z.read(e))
    return json.loads((folder / "report.json").read_text(encoding="utf-8"))


def settings(text: str, forced: dict) -> str:
    """config.ini text with `forced` {(section, key): value} in place."""
    out, section, left = [], "", dict(forced)

    def flush():
        for (sec, key) in [k for k in left if k[0].lower() == section.lower()]:
            out.append(f"{key} = {left.pop((sec, key))}")
    for line in text.splitlines():
        if line.startswith("["):
            flush()
            section = line.strip("[] ")
        key, _, value = line.partition("=")
        key = key.strip().lower()
        if PATHS.search(value.strip()):
            continue
        if not any(section.lower() == s.lower() and key == k.lower() for s, k in forced):
            out.append(line)
    flush()
    for (sec, key), value in left.items():
        out += [f"[{sec}]", f"{key} = {value}"]
    return "\n".join(out) + "\n"


def command(args, folder: Path, state: str, forced: dict) -> tuple[list, Path]:
    data = folder / "run"
    data.mkdir(exist_ok=True)
    text = folder / "settings.txt"
    (data / "config.ini").write_text(
        settings(text.read_text(encoding="utf-8", errors="replace") if text.is_file() else "", forced), encoding="utf-8")
    cmd = [str(args.game), "--no-launcher", "--data-dir", str(data), "--config", str(data / "config.ini"),
           "--load-state", str(folder / state)]
    rom = args.rom
    if not rom and (args.game.parent / "rom.cfg").is_file():
        rom = (args.game.parent / "rom.cfg").read_text(encoding="utf-8", errors="replace").strip()
        rom = rom.splitlines()[0].strip() if rom else None
    if not rom and args.check:
        raise SystemExit("--rom is needed: the game's folder has no rom.cfg")
    # Without one, a visible game looks beside itself, then asks.
    return cmd + (["--rom", str(rom)] if rom else []), data


def hidden_run(args, folder: Path, state: str, frames: int, inputs: bool) -> tuple[Path | None, str | None]:
    """Runs `frames` frames with no window; the last picture and WRAM CRC."""
    cmd, data = command(args, folder, state, HIDDEN)
    out = folder / ("before" if inputs else "moment")
    cmd += ["--unpaced", "--exit-at-frame", str(frames), "--capture-out", str(out), "--capture-size", "1024x896",
            "--capture-from", str(frames), "--capture-to", str(frames)]
    if inputs:
        cmd += ["--input-script", str(folder / "inputs.txt")]
    env = dict(os.environ, SDL_AUDIODRIVER="dummy", SDL_VIDEODRIVER="dummy", SDL_XINPUT_ENABLED="0",
               SDL_JOYSTICK_HIDAPI="0", SDL_JOYSTICK_RAWINPUT="0", SDL_JOYSTICK_DIRECTINPUT="0",
               SDL_JOYSTICK_WGI="0", SDL_JOYSTICK_GAMEINPUT="0", SNESRECOMP_STATE_TRACE=str(data / "trace.csv"))
    run = subprocess.run(cmd, cwd=args.game.parent, env=env, capture_output=True, text=True, errors="replace",
                         timeout=300)
    (folder / f"{out.name}-log.txt").write_text(run.stdout + run.stderr, encoding="utf-8")
    picture = out / f"frame_{frames:06d}.png"
    trace = data / "trace.csv"
    rows = list(csv.reader(trace.open())) if trace.is_file() else []
    trace.unlink(missing_ok=True)
    if run.returncode or not picture.is_file():
        print(f"the game stopped with code {run.returncode}; see {folder / (out.name + '-log.txt')}")
        return None, None
    return picture, rows[-1][1] if rows else None


def check(args, folder: Path, info: dict) -> int:
    good = 0
    if info.get("state"):
        picture, _ = hidden_run(args, folder, "state.sav", 1, False)
        if picture:
            print(f"the moment, one frame on: {picture}")
            good += 1
    if info.get("before_frames"):
        picture, crc = hidden_run(args, folder, "before.sav", int(info["before_frames"]), True)
        if picture:
            same = crc == info.get("wram_crc32")
            print(f"played again from {info['before_frames']} frames before: {picture}")
            print("  the game's memory ends up the same as the player's" if same else
                  f"  it does NOT end up the same (memory {crc}, the player's {info.get('wram_crc32')}):\n"
                  "  another build of the game, mods, or something the buttons do not explain")
            good += 1
    return 0 if good else 1


def main() -> int:
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("report", type=Path)
    ap.add_argument("--game", type=lambda p: Path(p).resolve())
    ap.add_argument("--rom", type=lambda p: Path(p).resolve())
    ap.add_argument("--before", action="store_true")
    ap.add_argument("--check", action="store_true")
    ap.add_argument("--to", type=Path, help="unpack here and keep it (default: a new temporary folder)")
    args = ap.parse_args()
    if args.game and not args.game.is_file():
        raise SystemExit(f"{args.game}: no such game; was it moved?")
    if args.to and args.to.exists() and any(args.to.iterdir()):
        raise SystemExit(f"{args.to} is not empty")
    folder = (args.to or Path(tempfile.mkdtemp(prefix="snes-report-"))).resolve()
    info = unpack(args.report, folder)
    text = folder / "report.txt"
    # Windows consoles may not have every letter a player can type.
    sys.stdout.reconfigure(errors="replace")
    said = text.read_text(encoding="utf-8", errors="replace").split("\nTo see it:")[0] if text.is_file() else str(info)
    print("".join(c for c in said if c == "\n" or c.isprintable()))   # no terminal codes from a stranger
    print(f"unpacked: {folder}")
    if not args.game:
        return 0
    if args.check:
        return check(args, folder, info)
    state = "before.sav" if args.before else "state.sav"
    if not (folder / state).is_file():
        raise SystemExit(f"this report has no {state}")
    cmd, data = command(args, folder, state, {})
    if args.before:
        cmd += ["--input-script", str(folder / "inputs.txt")]
    code = subprocess.run(cmd, cwd=args.game.parent).returncode
    shutil.rmtree(data, ignore_errors=True)
    return code


if __name__ == "__main__":
    raise SystemExit(main())
