#!/usr/bin/env python3
"""Set a port up to replay a published TAS, and find where a replay leaves it.

A movie replays only on a port that reproduces the recorder's cycle edges.
`profile` reads an imported recording (tools/tas_inputs.py) and names the
switches for its recorder, or refuses a recorder snesrecomp does not model.
`apply` writes them into a project's marked block in src/game_rtl.c. `locate`
finds the first frame where a replay leaves a reference, and `watch` reports a
running replay's progress, stalls and exit. Nothing here runs an emulator or
downloads anything. See docs/TAS_DISCOVERY.md.
"""
from __future__ import annotations

import argparse
import csv
import json
from pathlib import Path
import sys
import time

BEGIN = "/* snesrecomp-tas-profile:begin"
END = "/* snesrecomp-tas-profile:end */"
SUPPORTED = "BizHawk's BSNES core (bsnes 0.87 libsnes, BizHawk 2.0-2.6)"


class Refusal(Exception):
    """The recording cannot be replayed faithfully here."""


def load_metadata(path):
    recording = json.loads(Path(path).read_text(encoding="utf-8"))
    if recording.get("format") != "snes-input-recording-1":
        raise Refusal(f"{path}: not a snes-input-recording-1 file (import it with tools/tas_inputs.py)")
    origin = recording.get("origin") or {}
    return origin.get("kind"), origin.get("metadata") or {}, recording


def select_profile(kind, metadata):
    """The recorder profile for an imported recording, or Refusal."""
    if kind != "bk2":
        raise Refusal(f"a {kind or 'unknown'} recording: only {SUPPORTED} is modeled; "
                      "its timing would desync for reasons unrelated to the port")
    header = metadata.get("header") or {}
    core = header.get("Core", "")
    settings = ((metadata.get("sync_settings") or {}).get("o")) or {}
    settings_type = settings.get("$type", "")
    if core != "BSNES" or (settings_type and "LibsnesCore" not in settings_type):
        found = core or "no Core header"
        if settings_type:
            found += f", settings {settings_type.split(',')[0].rsplit('.', 1)[-1]}"
        raise Refusal(f"recorded on {found}: only {SUPPORTED} is modeled; "
                      "a later bsnes, Snes9x or Faust movie would desync for reasons unrelated to the port")
    notes = []
    if not settings:
        notes.append("no SyncSettings.json: assuming BizHawk's defaults (two pads, randomized initial state)")

    def flag(name, default):
        value = settings.get(name, default)
        return value if isinstance(value, bool) else str(value).lower() in ("1", "true")

    ports = []
    for slot, name in enumerate(("LeftPort", "RightPort")):
        value = settings.get(name, 1)
        try:
            value = int(value)
        except (TypeError, ValueError):
            raise Refusal(f"{name}={value!r}: only standard pads or empty ports are modeled")
        if value not in (0, 1):
            raise Refusal(f"{name}={value}: only standard pads (1) or empty ports (0) are modeled")
        ports.append(value)
    if ports[0] == 0:
        raise Refusal("LeftPort is empty: a movie with no first pad is not modeled")
    return {
        "name": "bizhawk-bsnes087",
        "recorder": f"BizHawk {header.get('OriginalEmuVersion', '').replace('Version ', '') or '?'} BSNES",
        "power_ram": flag("RandomizedInitialState", True),
        "ports": ports,
        "environment": {"SNESRECOMP_TAS_INPUT_BOUNDARY": "vblank-edge"},
        "notes": notes,
    }


def profile_block(profile):
    """The C region `apply` writes between the markers."""
    lines = [
        f"{BEGIN} -- written by tools/tas_setup.py apply ({profile['recorder']}). */",
        '#include "common_rtl.h"',
        '#include "snes/joypad.h"',
        '#include "snes/snes.h"',
        "#include <stdlib.h>",
        "/* The recorder's cycle edges (docs/TAS_DISCOVERY.md, BizHawk BSNES",
        " * recorder profile). Every switch is opt-in and game-agnostic. */",
        "static void GameTasProfile(void)",
        "{",
        "    if (!RtlApuUseTimingProfile(RTL_APU_TIMING_BSNES_087)) abort();",
        "    RtlApuUseMasterClock(true, 0);",
        "    joypad_set_auto_read_latched(1);",
        "    snes_set_rdnmi_edge_timing(true);",
    ]
    if profile["power_ram"]:
        lines.append("    snes_set_power_ram_bsnes087(true);")
    lines += [
        "    snes_set_hvbjoy_bsnes087(true);",
        "    snes_set_dma_fetch_exact(true);",
        "    snes_set_hdma_cycle_exact(true);",
    ]
    for slot, connected in enumerate(profile["ports"]):
        if not connected:
            lines.append(f"    RtlSetPadConnected({slot}, 0);  /* empty port: reads 0 */")
    lines += ["}", END]
    return "\n".join(lines) + "\n"


def apply_profile(project, profile):
    rtl = Path(project) / "src" / "game_rtl.c"
    if not rtl.is_file():
        raise Refusal(f"{rtl} not found")
    with open(rtl, encoding="utf-8", newline="") as handle:
        text = handle.read()
    eol = "\r\n" if "\r\n" in text else "\n"
    block = profile_block(profile).replace("\n", eol)
    begin = text.find(BEGIN)
    end = text.find(END)
    if begin < 0 or end < begin:
        raise Refusal(f"{rtl} has no snesrecomp-tas-profile markers. Add this block at file scope and call "
                      "GameTasProfile() from the RtlGameInfo .initialize hook:\n\n" + profile_block(profile))
    start = text.rfind("\n", 0, begin) + 1
    stop = end + len(END)
    if text[stop:stop + len(eol)] == eol:
        stop += len(eol)
    updated = text[:start] + block + text[stop:]
    if "GameTasProfile()" not in updated[:start] + updated[start + len(block):]:
        raise Refusal(f"{rtl}: the block is in place but nothing calls GameTasProfile(); "
                      "call it from the .initialize hook")
    if updated != text:
        with open(rtl, "w", encoding="utf-8", newline="") as handle:
            handle.write(updated)
    return rtl, updated != text


def _read_nmi(path):
    rows = []
    with open(path, newline="", encoding="utf-8") as handle:
        for row in csv.reader(handle):
            if len(row) >= 3 and row[0].strip().lstrip("-").isdigit():
                rows.append((int(row[0]), row[1].strip().upper(), int(row[2])))
    return rows


def locate_nmi(reference, ours):
    """First NMI whose interrupted PC or master clock differs, as a dict."""
    ref, own = _read_nmi(reference), _read_nmi(ours)
    for index, (a, b) in enumerate(zip(ref, own)):
        if a[1:] != b[1:]:
            return {"index": index, "reference": a, "ours": b,
                    "previous": ref[index - 1] if index else None, "compared": index}
    return {"index": None, "compared": min(len(ref), len(own)),
            "reference_count": len(ref), "ours_count": len(own)}


def _luma(path):
    from PIL import Image  # optional dependency: only `locate frames` needs it
    with Image.open(path) as image:
        gray = image.convert("L")
        data = gray.tobytes()
    return sum(data) / max(1, len(data))


def _scene_cuts(directory, threshold):
    frames = sorted(p for p in Path(directory).iterdir()
                    if p.suffix.lower() in (".png", ".ppm") and p.stem.split("_")[-1].isdigit())
    cuts, dark_before = [], None
    numbers = [int(path.stem.split("_")[-1]) for path in frames]
    for number, path in zip(numbers, frames):
        dark = _luma(path) < threshold
        if dark_before is not None and dark != dark_before:
            cuts.append((number, "to-black" if dark else "from-black"))
        dark_before = dark
    return cuts, len(frames), (min(numbers), max(numbers)) if numbers else (0, -1)


def locate_frames(reference, ours, shift=0, threshold=2.0, tolerance=0):
    """First scene cut (to or from black) that moves between two frame captures,
    over the frame numbers both captures cover (ours + shift = reference)."""
    ref, ref_count, ref_span = _scene_cuts(reference, threshold)
    own, own_count, own_span = _scene_cuts(ours, threshold)
    low = max(ref_span[0], own_span[0] + shift) + tolerance + 1
    high = min(ref_span[1], own_span[1] + shift) - tolerance
    ref = [cut for cut in ref if low <= cut[0] <= high]
    own = [cut for cut in own if low <= cut[0] + shift <= high]
    for index, (a, b) in enumerate(zip(ref, own)):
        if a[1] != b[1] or abs((b[0] + shift) - a[0]) > tolerance:
            return {"index": index, "reference": a, "ours": b, "frames": (ref_count, own_count)}
    if len(ref) != len(own):
        index = min(len(ref), len(own))
        return {"index": index, "reference": ref[index] if index < len(ref) else None,
                "ours": own[index] if index < len(own) else None, "frames": (ref_count, own_count)}
    return {"index": None, "cuts": len(ref), "frames": (ref_count, own_count)}


def _snapshot(run):
    run = Path(run)
    newest, files, frames, checkpoints = 0.0, 0, 0, 0
    for path in run.rglob("*"):
        if not path.is_file():
            continue
        files += 1
        newest = max(newest, path.stat().st_mtime)
        if path.suffix.lower() in (".png", ".ppm"):
            frames += 1
        elif path.suffix.lower() == ".sav":
            checkpoints += 1
    log = run / "run.log"
    size = log.stat().st_size if log.is_file() else 0
    return {"newest": newest, "files": files, "frames": frames, "checkpoints": checkpoints, "log": size}


def _log_tail(run, lines=8):
    log = Path(run) / "run.log"
    if not log.is_file():
        return []
    return log.read_text(encoding="utf-8", errors="replace").splitlines()[-lines:]


def _finished(run):
    for line in _log_tail(run, 40):
        if " exit: " in line or line.startswith("exit:"):
            return line.strip()
    return None


def watch(run, stall_seconds=120.0, interval=5.0, timeout=None, out=sys.stdout, clock=time.monotonic,
          sleep=time.sleep):
    """Report progress until the run logs its exit (0), stalls (2) or times out (3)."""
    started = clock()
    last = _snapshot(run)
    changed = started
    while True:
        done = _finished(run)
        if done:
            ok = "RUN_FRAMES reached" in done or "exit: 0" in done
            print(f"[watch] finished: {done}", file=out)
            return 0 if ok else 1
        now = clock()
        if timeout is not None and now - started >= timeout:
            print(f"[watch] gave up after {now - started:.0f}s without an exit line", file=out)
            return 3
        if now - changed >= stall_seconds:
            print(f"[watch] STALL: nothing in {run} changed for {now - changed:.0f}s "
                  f"(frames {last['frames']}, checkpoints {last['checkpoints']}, log {last['log']} bytes). "
                  "Last log lines:", file=out)
            for line in _log_tail(run):
                print(f"  {line}", file=out)
            return 2
        sleep(interval)
        current = _snapshot(run)
        if current != last:
            changed = clock()
            if (current["frames"], current["checkpoints"]) != (last["frames"], last["checkpoints"]):
                print(f"[watch] +{changed - started:.0f}s frames {current['frames']}, "
                      f"checkpoints {current['checkpoints']}", file=out)
            last = current


def _print_profile(profile):
    print(f"recorder: {profile['recorder']} -> profile {profile['name']}")
    for note in profile["notes"]:
        print(f"note: {note}")
    for name, value in profile["environment"].items():
        print(f"environment: {name}={value}")
    print()
    print(profile_block(profile), end="")


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__.splitlines()[0])
    commands = parser.add_subparsers(dest="command", required=True)
    show = commands.add_parser("profile", help="name the recorder profile for an imported recording")
    show.add_argument("recording")
    show.add_argument("--json", action="store_true")
    put = commands.add_parser("apply", help="write the profile into PROJECT/src/game_rtl.c")
    put.add_argument("recording")
    put.add_argument("--project", required=True)
    find = commands.add_parser("locate", help="find where a replay leaves a reference")
    kinds = find.add_subparsers(dest="kind", required=True)
    nmi = kinds.add_parser("nmi", help="compare NMI traces (frame,PC,master clock)")
    nmi.add_argument("--reference", required=True)
    nmi.add_argument("--ours", required=True)
    frames = kinds.add_parser("frames", help="compare scene cuts between two frame captures")
    frames.add_argument("--reference", required=True)
    frames.add_argument("--ours", required=True)
    frames.add_argument("--shift", type=int, default=0, help="add to our frame numbers")
    frames.add_argument("--tolerance", type=int, default=0)
    frames.add_argument("--threshold", type=float, default=2.0, help="mean luma below this is black")
    look = commands.add_parser("watch", help="report a running replay's progress, stall or exit")
    look.add_argument("run")
    look.add_argument("--stall-seconds", type=float, default=120.0)
    look.add_argument("--interval", type=float, default=5.0)
    look.add_argument("--timeout", type=float)
    args = parser.parse_args(argv)
    try:
        if args.command in ("profile", "apply"):
            kind, metadata, _ = load_metadata(args.recording)
            profile = select_profile(kind, metadata)
            if args.command == "profile":
                if args.json:
                    print(json.dumps(profile, indent=2))
                else:
                    _print_profile(profile)
                return 0
            path, changed = apply_profile(args.project, profile)
            print(f"{'updated' if changed else 'unchanged'}: {path}")
            for name, value in profile["environment"].items():
                print(f"set at run time: {name}={value}")
            return 0
        if args.command == "locate" and args.kind == "nmi":
            found = locate_nmi(args.reference, args.ours)
            if found["index"] is None:
                print(f"no divergence in {found['compared']} NMIs "
                      f"(reference {found['reference_count']}, ours {found['ours_count']})")
                return 0
            ref, own = found["reference"], found["ours"]
            print(f"first divergence at NMI {found['index']}: reference frame {ref[0]} {ref[1]} @ {ref[2]}, "
                  f"ours frame {own[0]} {own[1]} @ {own[2]} ({own[2] - ref[2]:+d} clocks)")
            print(f"next: SNESRECOMP_INSN_TRACE=insn.csv SNESRECOMP_INSN_TRACE_FRAMES={own[0] - 1}-{own[0]} "
                  "and the same frames from the reference; the first instruction whose PC or clock "
                  "differs names the cycle rule")
            return 1
        if args.command == "locate":
            found = locate_frames(args.reference, args.ours, args.shift, args.threshold, args.tolerance)
            if found["index"] is None:
                print(f"scene cuts agree: {found['cuts']} cuts over {found['frames'][0]}/{found['frames'][1]} frames")
                return 0
            print(f"first moved scene cut #{found['index']}: reference {found['reference']}, ours {found['ours']}")
            print("next: an NMI trace up to that frame on both sides narrows it to one frame")
            return 1
        return watch(args.run, args.stall_seconds, args.interval, args.timeout)
    except Refusal as refusal:
        print(f"refused: {refusal}", file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
