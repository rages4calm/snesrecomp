#!/usr/bin/env python3
"""Replay source-bound TAS inputs, then explore from same-build checkpoints.

The controller supplies ordinary controller inputs only. Coverage is evidence
of observed fallback work, not permission to promote generated code. Each
chunk uses a fresh process and a genuine checkpoint; no foreign state is read.

Discovery never requires sync with the movie's recorder. Coverage is whatever
this build actually executed, so a replay that drifts off the published route
still contributes everything it ran: the movie is always replayed to its end.
A long stretch with nothing new is reported as "probably desynced or
incompatible" (r043v/deepeel's stagnation rule), and exact sync against a
reference trace is an optional, separately reported qualification.
"""
from __future__ import annotations

import argparse
from collections import deque
import hashlib
import json
import math
import os
from pathlib import Path
import sys
import time

if __package__ in (None, ""):
    sys.path.insert(0, str(Path(__file__).resolve().parents[1]))

from tools.coverage_replay import run_case
from tools.tier2_ingest import audit as coverage_audit
from tools.tas_inputs import (PATTERNS, Timeline, export_script, generate_runs,
                              load_recording, script_lines, write_recording)
from tools.tas_setup import locate_nmi
from v2.coverage_profile import load_profiles, row_key

FORMAT = "snes-tas-discovery-1"
# Four runs per cut, split as deepeel's campaign (CAMP_RANDOM_RUNS 4; of them
# CAMP_RANDOM_NO_START 2 never press Start and CAMP_RANDOM_NO_SELECT 1 of those
# never presses Select either). deepeel's other runs replay random 5 s movie
# segments or random pads; here that is one of each.
COHORTS = ("random", "recorded_segments", "random_no_menu", "random_no_start")
# deepeel CAMP_MOVIE_STALL: movie frames with nothing new before a baseline
# replay is reported as probably desynced or incompatible (10 min of game time).
MOVIE_STALL_FRAMES = 36000
# deepeel's campaign queue (src/explore/campaign.h at 0d81175): a run whose
# chunk finds DEEP_MIN new keys saves that chunk's end state as a new item
# (CAMP_DEEP_MIN 32, at most one per chunk); an item whose runs found
# AGAIN_MIN keys is requeued with other seeds, up to MAX_PLAYS plays
# (CAMP_RANDOM_AGAIN 64, CAMP_RANDOM_PASSES 12). Keys here are observation
# keys (fallback entry identities), not ROM bytes as in deepeel.
DEEP_MIN_KEYS, AGAIN_MIN_KEYS, MAX_PLAYS = 32, 64, 12
MAX_QUEUE_ITEMS = 20_000
# deepeel's post-movie phase ("attract mode (no input)" in campaign.h, as of
# 471aa2f): from the movie's end state, no input, at least
# CAMP_POST_ATTRACT_MIN 14400 frames, then stop after CAMP_POST_ATTRACT_STALL
# 7200 with nothing new (an ending may walk known code for long). Its cap is
# the boot attract's CAMP_ATTRACT_MAX 216000 (1 h of game time).
POST_MOVIE = "post_movie"
POST_MIN_FRAMES, POST_STALL_FRAMES, POST_MAX_FRAMES = 14400, 7200, 216000
POST_MAX_WALL_SECONDS = 3600
# deepeel's boot attract: from power-on, no input, at least CAMP_ATTRACT_MIN
# 36000 frames, then stop after CAMP_ATTRACT_STALL 3600 with nothing new, capped
# at CAMP_ATTRACT_MAX 216000. Some games show most of themselves in attract mode.
BOOT_ATTRACT = "boot_attract"
BOOT_MIN_FRAMES, BOOT_STALL_FRAMES, BOOT_MAX_FRAMES = 36000, 3600, 216000
# Idle runs (no input): receipt name, cohort, and the limits that set them.
IDLE_RUNS = (("boot-attract", BOOT_ATTRACT, "boot"), ("post-movie", POST_MOVIE, "post"))
# Idle runs feed coverage only: deepeel (10c1c01) stopped queuing their
# snapshots, and on Plok the four tasks started from boot-attract snapshots
# found nothing. Experiments without the limit keep queuing them.
# The "deepeel" schedule (src/explore/stack.c at 0d81175). Every item is two
# tasks of CAMP_RANDOM_RUNS 4 runs: random pads (the first two never press
# Start, the first of those never presses Select either) and splices (random
# 5 s segments of the movie). Power-on has CAMP_BOOT_RANDOM_TASKS 4 random
# tasks. The next task is the one expected to find the most new keys per
# process second: what its technique found so far on items of the same pass
# kind and score magnitude, plus a prior that grows with the item's score
# (keys found where it was cut), corrected by what its neighbourhood of the
# game gave against expectation. One start in CAMP_FLOOR_EVERY 8 goes to the
# technique served least. Keys are observation keys, not ROM bytes.
TECHNIQUES = ("random", "splice")
TASK_RUNS = {"random": ("random_no_menu", "random_no_start", "random", "random"),
             "splice": ("recorded_segments",) * 4}
BOOT_RANDOM_TASKS = 4
PRIOR_KEYS, PRIOR_SCORE_DIV, PRIOR_SCORE_CAP, PRIOR_SECONDS, PRIOR_WEIGHT = 16, 16, 16000, 15, 4
REGION_FRAMES, REGION_PRIOR, FLOOR_EVERY, SCORE_BUCKETS = 1800, 256, 8, 17
SCHEDULES = ("cohorts", "deepeel")
MAX_JSON = 64 * 1024 * 1024
MAX_FRAMES = 10_000_000
BASE_ENVIRONMENT = {"path", "systemroot", "windir", "temp", "tmp", "comspec", "pathext",
                    "home", "userprofile", "appdata", "localappdata", "lang", "lc_all",
                    "ld_library_path", "dyld_library_path", "xdg_runtime_dir"}


def digest(path):
    result = hashlib.sha256()
    with Path(path).open("rb") as stream:
        for block in iter(lambda: stream.read(1024 * 1024), b""):
            result.update(block)
    return result.hexdigest()


def read_json(path):
    with Path(path).open("rb") as stream:
        raw = stream.read(MAX_JSON + 1)
    if len(raw) > MAX_JSON:
        raise ValueError(f"JSON exceeds 64 MiB: {path}")
    return json.loads(raw)


def write_json(path, value):
    # Immutable receipts, never a mutable progress file used as authority.
    with Path(path).open("x", encoding="utf-8", newline="\n") as stream:
        json.dump(value, stream, sort_keys=True, indent=2, allow_nan=False)
        stream.write("\n")


def under(root, name):
    if not isinstance(name, str):
        raise ValueError("Artifact path must be text")
    path = (root / name).resolve()
    if path == root.resolve() or not path.is_relative_to(root.resolve()):
        raise ValueError(f"Artifact escapes experiment: {name}")
    return path


def file_pin(path):
    path = Path(path).resolve(strict=True)
    if not path.is_file():
        raise ValueError(f"Expected file: {path}")
    return {"path": str(path), "sha256": digest(path),
            "size_bytes": path.stat().st_size}


def check_pin(pin):
    path = Path(pin["path"])
    if not path.is_file() or path.stat().st_size != pin["size_bytes"] or digest(path) != pin["sha256"]:
        raise ValueError(f"Bound input changed: {path}")


def artifact(root, path):
    path = Path(path).resolve(strict=True)
    if not path.is_relative_to(root.resolve()):
        raise ValueError("Evidence must live inside the experiment")
    return {"path": path.relative_to(root.resolve()).as_posix(),
            "size_bytes": path.stat().st_size, "sha256": digest(path)}


def check_artifact(root, pin):
    path = under(root, pin["path"])
    if not path.is_file() or path.stat().st_size != pin["size_bytes"] or digest(path) != pin["sha256"]:
        raise ValueError(f"Evidence changed or missing: {pin['path']}")
    return path


def positive(value, name, maximum=MAX_FRAMES, *, zero=False):
    if type(value) is not int or not (0 if zero else 1) <= value <= maximum:
        raise ValueError(f"Invalid {name}: {value!r}")


def validate_limits(limits):
    for name in ("baseline_frames", "checkpoint_frames", "chunk_frames", "min_frames",
                 "stagnation_frames", "max_frames", "hold_frames", "trials_per_cohort"):
        positive(limits[name], name, 1024 if name == "trials_per_cohort" else MAX_FRAMES)
    if limits["min_frames"] > limits["max_frames"]:
        raise ValueError("min_frames exceeds max_frames")
    for name in ("min_wall_seconds", "max_wall_seconds", "process_timeout"):
        value = limits[name]
        if type(value) not in (float, int) or not math.isfinite(value) or value < 0 or value > 86400:
            raise ValueError(f"Invalid {name}")
    if not limits["process_timeout"] or not limits["max_wall_seconds"]:
        raise ValueError("Process timeout and wall cap must be positive")
    if limits["min_wall_seconds"] > limits["max_wall_seconds"]:
        raise ValueError("Wall minimum exceeds wall cap")
    # Added after schema-1 experiments existed; absent means the old behaviour.
    if "movie_stall_frames" in limits:
        positive(limits["movie_stall_frames"], "movie_stall_frames")
    if limits.get("input_pattern", "block") not in PATTERNS:
        raise ValueError("Invalid input_pattern")
    for name in ("deep_min_keys", "again_min_keys"):
        if name in limits:
            positive(limits[name], name, 1_000_000, zero=True)
    if "max_plays" in limits:
        positive(limits["max_plays"], "max_plays", 1000)
    for prefix in ("post", "boot"):
        for name in (prefix + "_min_frames", prefix + "_stall_frames", prefix + "_max_frames"):
            if name in limits:
                positive(limits[name], name, zero=True)
        if limits.get(prefix + "_max_frames") and limits.get(prefix + "_min_frames", 0) > limits[prefix + "_max_frames"]:
            raise ValueError(f"{prefix}_min_frames exceeds {prefix}_max_frames")
    if limits.get("schedule", "cohorts") not in SCHEDULES:
        raise ValueError("Invalid schedule")
    if type(limits.get("idle_snapshots", True)) is not bool:
        raise ValueError("Invalid idle_snapshots")


def bound_inputs(config):
    for pin in [config["rom"], config["host"], *config["dependencies"]]:
        check_pin(pin)
    if config.get("host_config"):
        check_pin(config["host_config"])


def initialize(root, recording_path, rom, host, *, host_kind="reference", host_args=(),
               dependencies=(), host_config=None, baseline_frames=None,
               checkpoint_frames=300, trials_per_cohort=1, chunk_frames=300,
               min_frames=3600, stagnation_frames=600, max_frames=36000,
               min_wall_seconds=0, max_wall_seconds=600, process_timeout=120,
               hold_frames=8, input_pattern="deepeel", movie_stall_frames=MOVIE_STALL_FRAMES,
               random_seed=1, verify_checkpoints=True, sync_reference=None,
               input_boundary="host-frame", deep_min_keys=DEEP_MIN_KEYS,
               again_min_keys=AGAIN_MIN_KEYS, max_plays=MAX_PLAYS,
               post_min_frames=None, post_stall_frames=None, post_max_frames=None,
               boot_min_frames=None, boot_stall_frames=None, boot_max_frames=None, schedule="deepeel",
               idle_snapshots=False):
    root = Path(root).resolve()
    value = load_recording(recording_path, rom)
    timeline = Timeline(value)
    # Resolved here, not at definition, so a caller can change the defaults.
    post_min_frames = POST_MIN_FRAMES if post_min_frames is None else post_min_frames
    post_stall_frames = POST_STALL_FRAMES if post_stall_frames is None else post_stall_frames
    post_max_frames = POST_MAX_FRAMES if post_max_frames is None else post_max_frames
    boot_min_frames = BOOT_MIN_FRAMES if boot_min_frames is None else boot_min_frames
    boot_stall_frames = BOOT_STALL_FRAMES if boot_stall_frames is None else boot_stall_frames
    boot_max_frames = BOOT_MAX_FRAMES if boot_max_frames is None else boot_max_frames
    limits = dict(baseline_frames=timeline.frame_count if baseline_frames is None else baseline_frames,
                  checkpoint_frames=checkpoint_frames, trials_per_cohort=trials_per_cohort,
                  chunk_frames=chunk_frames, min_frames=min_frames,
                  stagnation_frames=stagnation_frames, max_frames=max_frames,
                  min_wall_seconds=min_wall_seconds, max_wall_seconds=max_wall_seconds,
                  process_timeout=process_timeout, hold_frames=hold_frames,
                  input_pattern=input_pattern, movie_stall_frames=movie_stall_frames,
                  deep_min_keys=deep_min_keys, again_min_keys=again_min_keys, max_plays=max_plays,
                  post_min_frames=post_min_frames, post_stall_frames=post_stall_frames,
                  post_max_frames=post_max_frames, boot_min_frames=boot_min_frames,
                  boot_stall_frames=boot_stall_frames, boot_max_frames=boot_max_frames,
                  schedule=schedule, idle_snapshots=idle_snapshots)
    validate_limits(limits)
    positive(random_seed, "random_seed", (1 << 64) - 1, zero=True)
    if limits["baseline_frames"] > timeline.frame_count:
        raise ValueError("Baseline exceeds the recording")
    cuts = 2 + (limits["baseline_frames"] - 1) // checkpoint_frames
    per_cut = (sum(len(runs) for runs in TASK_RUNS.values()) if schedule == "deepeel"
               else len(COHORTS) * trials_per_cohort)
    if cuts > 1001 or cuts * per_cut > 100_000:
        raise ValueError("Experiment exceeds 1001 checkpoints or 100000 trials; use a larger checkpoint interval")
    if host_kind not in ("reference", "desktop"):
        raise ValueError("Unknown host kind")
    if input_boundary not in ("host-frame", "vblank-edge"):
        raise ValueError("Unknown input boundary")
    if input_boundary != "host-frame" and host_kind != "desktop":
        raise ValueError("vblank-edge input delivery needs the desktop host")
    if sync_reference is not None and host_kind != "desktop":
        raise ValueError("A sync reference needs the desktop host, which writes the NMI trace")
    # Host launch flags controlling state, input and output belong to this
    # controller. Reject attempts to accidentally create two competing routes.
    reserved = ("--rom", "--input", "--input-script", "--script", "--frames", "--exit-at-frame",
                "--load-state", "--resume-state", "--config", "--capture", "--paused")
    for value_arg in host_args:
        if not isinstance(value_arg, str) or any(value_arg == flag or value_arg.startswith(flag + "=")
                                                or (flag == "--capture" and value_arg.startswith(flag))
                                                for flag in reserved):
            raise ValueError(f"Controller-owned host argument: {value_arg}")
    config = dict(format=FORMAT, schema=1, rom=file_pin(rom), host=file_pin(host),
                  host_kind=host_kind, host_args=list(host_args),
                  dependencies=[file_pin(path) for path in dependencies],
                  host_config=file_pin(host_config) if host_config else None,
                  launch_environment={key: value for key, value in os.environ.items()
                                      if key.lower() in BASE_ENVIRONMENT},
                  limits=limits, random_seed=random_seed,
                  verify_checkpoints=bool(verify_checkpoints),
                  controller={name: digest(Path(__file__).with_name(name))
                              for name in ("tas_replay.py", "tas_inputs.py", "coverage_replay.py", "tier2_ingest.py")},
                  coverage_reader=digest(Path(__file__).resolve().parents[1] / "recompiler/v2/coverage_profile.py"),
                  sync_reference=file_pin(sync_reference) if sync_reference else None,
                  input_boundary=input_boundary,
                  scope="Input discovery only; sync with the recorder is not required and is only reported "
                        "when a reference trace is bound. No completion, hardware or native qualification.")
    if config["rom"]["sha256"] != value["source"]["sha256"]:
        raise ValueError("Recording source mismatch")
    root.mkdir(parents=True, exist_ok=False)
    (root / "inputs").mkdir()
    (root / "runs").mkdir()
    (root / "receipts").mkdir()
    write_recording(value, root / "inputs/recording.json")
    config["recording"] = artifact(root, root / "inputs/recording.json")
    write_json(root / "experiment.json", config)
    return config


def open_experiment(root):
    root = Path(root).resolve()
    config = read_json(root / "experiment.json")
    if config.get("format") != FORMAT or config.get("schema") != 1:
        raise ValueError("Unsupported TAS discovery experiment")
    validate_limits(config["limits"])
    bound_inputs(config)
    if config.get("sync_reference"):
        check_pin(config["sync_reference"])
    for name, expected in config["controller"].items():
        if digest(Path(__file__).with_name(name)) != expected:
            raise ValueError("Controller changed; create a new experiment")
    if digest(Path(__file__).resolve().parents[1] / "recompiler/v2/coverage_profile.py") != config["coverage_reader"]:
        raise ValueError("Coverage reader changed; create a new experiment")
    value = load_recording(check_artifact(root, config["recording"]), config["rom"]["path"])
    return config, Timeline(value)


def observed_keys(profile):
    # Preserve processor, raw PCs, M/X, E and fallback reason. RAM byte
    # snapshots also contribute their historical hash; never reread live RAM.
    keys = {("instruction", *row_key(row)) for row in profile.costs
            if row["interpreted_instructions"] > 0}
    keys.update(("transfer", *row_key(row)) for row in profile.discoveries
                if sum(row[name] for name in ("observed_hits", "completed_hits", "yielded_hits", "bail_hits")))
    keys.update(("ram_snapshot", row["entry_pc24"], row.get("entry_mx"),
                 row.get("emulation"), row.get("hash")) for row in profile.ram_routines)
    return keys


def profile_for(root, config, run_path):
    checkpoint = read_json(run_path / "coverage.json")
    if (checkpoint.get("schema") != "snesrecomp tier2 coverage v2"
            or checkpoint.get("checkpoint_complete") is not True):
        raise ValueError("A complete original v2 coverage checkpoint is required")
    files = [run_path / "coverage.json"]
    journal = run_path / "coverage.jsonl"
    if journal.is_file():
        files.append(journal)
    profile = load_profiles(files, expected_rom=config["rom"]["sha256"])
    if profile.identity.get("build_digest") != config["host"]["sha256"]:
        raise ValueError("Captured executable differs from bound host")
    if profile.warnings:
        raise ValueError("Incomplete/unqualified capture: " + "; ".join(profile.warnings))
    return profile


def lookahead_rows(config, runs):
    """With vblank-edge delivery the last field edge of a chunk installs the
    NEXT frame's row before the automatic read latches, so it is part of the
    chunk's end state. A chunk's script therefore carries that one extra row
    (the host still stops at the chunk's own last frame); without it every
    chunk would end holding "no buttons" instead of the real next row."""
    return runs if config.get("input_boundary", "host-frame") == "vblank-edge" else []


def movie_lookahead(config, timeline, frame):
    return lookahead_rows(config, timeline.slice_runs(frame, 1)) if frame < timeline.frame_count else []


def trial_inputs(config, timeline, cohort, seed, start, count):
    """A trial's ordinary inputs; the idle runs hold every pad released."""
    limits = config["limits"]
    if cohort in (POST_MOVIE, BOOT_ATTRACT):
        return [{"frames": count, "masks": [0] * timeline.ports}]
    return generate_runs(timeline, cohort, seed, start, count, limits["hold_frames"],
                         limits.get("input_pattern", "block"))


def trial_rules(config, cohort):
    """Minimum, stall, frame cap and wall cap for one kind of run."""
    limits = config["limits"]
    for _, idle, prefix in IDLE_RUNS:
        if cohort == idle:
            return dict(min=limits[prefix + "_min_frames"], stall=limits[prefix + "_stall_frames"],
                        max=limits[prefix + "_max_frames"],
                        wall=max(limits["max_wall_seconds"], POST_MAX_WALL_SECONDS))
    return dict(min=limits["min_frames"], stall=limits["stagnation_frames"],
                max=limits["max_frames"], wall=limits["max_wall_seconds"])


def trial_lookahead(config, timeline, cohort, seed, frame):
    if config.get("input_boundary", "host-frame") != "vblank-edge":
        return []
    return trial_inputs(config, timeline, cohort, seed, frame, 1)


def execute_chunk(root, config, name, runs, *, seed=None, checkpoint_every=0, timeout=None, deadline=None,
                  extra_env=None, lookahead=()):
    """Retain a launch claim before starting; any exception leaves a failed case."""
    bound_inputs(config)
    frames = sum(row["frames"] for row in runs)
    positive(frames, "chunk frames")
    script = root / "inputs" / (name + ".txt")
    export_script(list(runs) + list(lookahead), script)
    run_path = root / "runs" / name
    claim = {"name": name, "frames": frames, "input": artifact(root, script),
             "seed": seed, "checkpoint_every": checkpoint_every,
             "experiment_sha256": digest(root / "experiment.json")}
    write_json(root / "receipts" / (name + ".claim.json"), claim)
    command = [config["host"]["path"], config["rom"]["path"], *config["host_args"],
               "--input-script", "{run}/input.txt", "--exit-at-frame", str(frames),
               "--capture-out", "{run}/frames", "--capture-size", "256x224",
               "--capture-from", str(frames), "--capture-to", str(frames)]
    copies = {str(script): "input.txt"}
    files = {"saves/.keep": ""}
    if config["host_kind"] == "desktop":
        command += ["--no-launcher", "--config", "{run}/config.ini"]
        if config["host_config"]:
            copies[config["host_config"]["path"]] = "config.ini"
        else:
            files["config.ini"] = ("[General]\nAutosave=0\nDisableFrameDelay=1\n"
                                   "[Graphics]\nOutputMethod=SDL\nNoSpriteLimits=0\n"
                                   "[Sound]\nEnableAudio=0\n[GamepadMap]\n"
                                   "EnableGamepad1=false\nEnableGamepad2=false\n")
    if seed:
        seed_path = check_artifact(root, seed)
        copies[str(seed_path)] = "start.sav"
        command += ["--load-state", "{run}/start.sav"]
    env = {**config["launch_environment"], "SNESRECOMP_TAS_DIR": "{run}",
           "SNESRECOMP_TAS_CHECKPOINT_EVERY": str(checkpoint_every),
           "SNESRECOMP_SAVE_ROOT": "{run}/saves", "SDL_AUDIODRIVER": "dummy",
           "SDL_VIDEODRIVER": "dummy", **(extra_env or {})}
    if config.get("input_boundary", "host-frame") != "host-frame":
        # Where movie rows are installed (docs/TAS_DISCOVERY.md); a BizHawk
        # movie needs vblank-edge to follow its route at all.
        env["SNESRECOMP_TAS_INPUT_BOUNDARY"] = config["input_boundary"]
    case = dict(command=command, env=env, environment_allowlist=[], copies=copies, files=files,
                rom_sha256=config["rom"]["sha256"], route=name,
                timeout=timeout or config["limits"]["process_timeout"], process_deadline=deadline)
    result = run_case(case, run_path)
    errors = list(result["warnings"])
    try:
        bound_inputs(config)
        check_artifact(root, claim["input"])
    except (ValueError, OSError) as exc:
        errors.append(str(exc))
    if result["returncode"] != 0:
        errors.append(f"Host failed: {result['returncode']}")
    summary_path = run_path / "tas-session.json"
    summary = read_json(summary_path) if summary_path.is_file() else {}
    if (summary.get("schema") != "snesrecomp tas session v1" or summary.get("success") is not True
            or summary.get("completed_frames") != frames or summary.get("requested_frames") != frames):
        errors.append("Missing/failed TAS session or wrong completed frame count")
    checkpoints = []
    seen_frames = set()
    for row in summary.get("checkpoints", []):
        frame = row["frame"]
        positive(frame, "checkpoint frame", frames, zero=True)
        expected_name = f"checkpoint_{frame:09d}.sav"
        if row["path"] != expected_name or frame in seen_frames:
            raise ValueError("Invalid or duplicate runtime checkpoint")
        seen_frames.add(frame)
        checkpoints.append({"frame": frame, "artifact": artifact(root, run_path / expected_name)})
    expected_frames = {0, frames}
    if checkpoint_every:
        expected_frames.update(range(checkpoint_every, frames, checkpoint_every))
    if seen_frames != expected_frames:
        errors.append("Runtime checkpoint bank differs from requested cuts")
    profile = None
    try:
        profile = profile_for(root, config, run_path)
    except (OSError, ValueError) as exc:
        errors.append(str(exc))
    # Freeze all raw artifacts, including failures. Receipts are the authority,
    # not a projection whose counters can accidentally invent successful work.
    retained = [artifact(root, path) for path in sorted(run_path.rglob("*")) if path.is_file()]
    receipt = {"name": name, "claim": artifact(root, root / "receipts" / (name + ".claim.json")),
               "success": not errors, "errors": errors, "frames": frames,
               "process_seconds": result["seconds"], "checkpoints": checkpoints,
               "artifacts": retained}
    write_json(root / "receipts" / (name + ".result.json"), receipt)
    if errors:
        raise RuntimeError(f"{name}: " + "; ".join(errors))
    return receipt, profile


def validate_receipt(root, config, name):
    receipt = read_json(root / "receipts" / (name + ".result.json"))
    claim_path = check_artifact(root, receipt["claim"])
    claim = read_json(claim_path)
    if claim["experiment_sha256"] != digest(root / "experiment.json"):
        raise ValueError("Experiment configuration changed since original launch")
    check_artifact(root, claim["input"])
    if claim["seed"]:
        check_artifact(root, claim["seed"])
    for pin in receipt["artifacts"]:
        check_artifact(root, pin)
    run_path = root / "runs" / name
    actual_files = {path.relative_to(root).as_posix() for path in run_path.rglob("*") if path.is_file()}
    pinned_files = {pin["path"] for pin in receipt["artifacts"]}
    if actual_files != pinned_files or not {f"runs/{name}/{file}" for file in
            ("input.txt", "run.log", "result.json", "tas-session.json", "coverage.json")} <= pinned_files:
        raise ValueError("Receipt does not cover the complete original run")
    raw_result = read_json(run_path / "result.json")
    if (raw_result.get("returncode") != 0 or raw_result.get("warnings")
            or raw_result.get("seconds") != receipt["process_seconds"]):
        raise ValueError("Receipt disagrees with original process outcome")
    if digest(run_path / "input.txt") != claim["input"]["sha256"]:
        raise ValueError("Host script differs from launch input")
    summary = read_json(root / "runs" / name / "tas-session.json")
    if (claim["name"] != name or receipt["name"] != name or claim["frames"] != receipt["frames"]
            or summary.get("success") is not True or summary.get("completed_frames") != claim["frames"]
            or summary.get("requested_frames") != claim["frames"]):
        raise ValueError("Receipt disagrees with original launch or runtime summary")
    expected_checkpoints = [{"frame": row["frame"],
        "artifact": artifact(root, root / "runs" / name / row["path"])}
        for row in summary["checkpoints"]]
    if expected_checkpoints != receipt["checkpoints"]:
        raise ValueError("Receipt disagrees with raw checkpoint bank")
    if receipt["success"] is not True or receipt["errors"]:
        raise RuntimeError(f"Retained failed attempt {name}; start a new experiment after investigating")
    profile = profile_for(root, config, root / "runs" / name)
    return receipt, profile


def final_checkpoint(receipt):
    return next(row["artifact"] for row in receipt["checkpoints"] if row["frame"] == receipt["frames"])


def write_gap_report(root, config, profile, name):
    report = coverage_audit(profile)
    report["scope"] = ("Observed fallback work on this exact route/build. Instruction identities are PC/MX/E; "
                       "self-modifying opcode-byte identities are not tracked by the existing cost collector. "
                       "No unvisited-code, native-correctness, TAS-sync or game-completion claim.")
    write_json(root / "receipts" / (name + ".gaps.json"), report)


def stagnation_report(limits, segments):
    """Novelty along the baseline replay, from the per-segment continuation runs.

    `segments` is [(start, end, observation_keys)] in movie order. A stretch of
    movie_stall_frames with no new key is deepeel's stagnation signal: the
    replay has probably left the published route (desync) or the build cannot
    play it (incompatible). Coverage on both sides of it is kept either way.
    """
    threshold = limits.get("movie_stall_frames", MOVIE_STALL_FRAMES)
    seen, rows = set(), []
    last_new, quiet_from, longest = 0, None, 0
    for start, end, keys in segments:
        fresh = keys - seen
        seen |= keys
        rows.append({"from": start, "to": end, "new_keys": len(fresh)})
        if fresh:
            last_new = end
            continue
        quiet = end - last_new
        longest = max(longest, quiet)
        if quiet >= threshold and quiet_from is None:
            quiet_from = last_new
    frames = limits["baseline_frames"]
    if not segments:
        status = "not_measured"
    elif quiet_from is not None:
        status = "stagnation"
    elif frames < threshold:
        status = "too_short"
    else:
        status = "ok"
    quiet_at_end = frames - last_new if segments else 0
    ok = f"No stretch of {threshold} frames without new coverage."
    if status == "ok" and quiet_at_end * 2 >= threshold:
        # Below the threshold only because the movie ended: say so, without
        # moving the documented threshold.
        ok += f" The last {quiet_at_end} frames found nothing new."
    meaning = {
        "stagnation": (f"Probably desynced or incompatible: nothing new for {threshold} frames from "
                       f"frame {quiet_from}. Coverage from the whole replay is kept."),
        "ok": ok,
        "too_short": f"The baseline is shorter than the {threshold}-frame stagnation threshold.",
        "not_measured": "No per-segment continuations ran (checkpoint verification skipped).",
    }[status]
    return {"status": status, "meaning": meaning, "threshold_frames": threshold,
            "baseline_frames": frames, "last_new_frame": last_new,
            "quiet_from_frame": quiet_from, "longest_quiet_frames": longest,
            "quiet_at_end_frames": quiet_at_end, "segments": rows,
            "scope": ("Novelty counts interpreted-fallback observation keys, not ROM bytes as deepeel "
                      "does: replay the baseline on a build that interprets most code, or compiled "
                      "stretches will read as quiet.")}


def sync_report(root, config):
    """Optional qualification: the baseline's NMI trace against a bound reference."""
    trace = root / "runs" / "baseline" / "nmipc.csv"
    if not trace.is_file():
        return {"status": "no_trace", "meaning": "The host wrote no NMI trace for the baseline."}
    found = locate_nmi(config["sync_reference"]["path"], trace)
    if found["index"] is None:
        return {"status": "synced", "compared_nmis": found["compared"],
                "meaning": f"All {found['compared']} compared frame interrupts match the reference."}
    ref, own = found["reference"], found["ours"]
    return {"status": "diverged", "first_divergence_nmi": found["index"],
            "reference": list(ref), "ours": list(own),
            "meaning": (f"Leaves the reference at NMI {found['index']} (reference frame {ref[0]}). "
                        "Discovery is unaffected; this only qualifies sync.")}


def write_once(path, value):
    """Write a derived report, or check an existing one still matches."""
    if path.is_file():
        if read_json(path) != json.loads(json.dumps(value)):
            raise ValueError(f"Derived report differs from retained evidence: {path.name}")
    else:
        write_json(path, value)


def trial_name(item, cohort, index):
    base = f"trial-{item['id']:05d}" + (f"-p{item['pass']:02d}" if item["pass"] else "")
    return f"{base}-{cohort}-{index:03d}"


def bitrev(value):
    """deepeel's tie-break key: bit-reversed index, so ties spread over the game."""
    return int(f"{value & 0xFFFFFFFF:032b}"[::-1], 2)


def score_bucket(score):
    bucket = 0
    while score and bucket < SCORE_BUCKETS - 1:
        score >>= 1
        bucket += 1
    return bucket


def weighted_campaign(config, baseline, idle, cut_scores):
    """The "deepeel" schedule (see TASK_RUNS): a pool of (technique, item)
    tasks, each four runs, picked by expected new keys per process second."""
    limits = config["limits"]
    again = limits.get("again_min_keys", 0)
    plays = limits.get("max_plays", 1)
    tasks, stats, regions = [], {}, {}
    picked = dict.fromkeys(TECHNIQUES, 0)
    launches = 0
    counter = {"id": 0, "deep": 0}

    def add(item, techniques=TECHNIQUES):
        tasks.extend({"tech": tech, "item": item} for tech in techniques)

    def new_item(seed, origin, score, key, techniques=TECHNIQUES):
        if counter["id"] >= MAX_QUEUE_ITEMS:
            return
        add({"id": counter["id"], "pass": 0, "seed": seed, "origin": origin, "score": score, "key": key},
            techniques)
        counter["id"] += 1

    def snapshot(snap, origin):
        new_item(snap, origin, snap.get("found", 0), bitrev(counter["deep"]))
        counter["deep"] += 1

    def rate(task):
        item = task["item"]
        keys, seconds = stats.get((task["tech"], item["pass"] != 0, score_bucket(item["score"])), (0, 0.0))
        prior = PRIOR_KEYS + min(item["score"], PRIOR_SCORE_CAP) / PRIOR_SCORE_DIV
        return (keys + PRIOR_WEIGHT * prior) / (seconds + PRIOR_WEIGHT * PRIOR_SECONDS)

    def region(task):
        return min(task["item"]["seed"]["frame"] // REGION_FRAMES, 511)

    def priority(task):
        expected, got = regions.get(region(task), (0.0, 0))
        return rate(task) * min(4.0, max(0.25, (got + REGION_PRIOR) / (expected + REGION_PRIOR)))

    cuts = sorted(baseline["checkpoints"], key=lambda row: row["frame"])
    for index, seed in enumerate(cuts):
        new_item(seed, "baseline", cut_scores.get(seed["frame"], 0), bitrev(index))
    for key in range(1, BOOT_RANDOM_TASKS):  # more power-on pad runs, each its own seeds
        new_item(cuts[0], "power-on", 0, key, ("random",))
    for trial in idle_queued(config, idle):
        for snap in trial.get("snapshots", ()):
            snapshot(snap, trial["name"])
    while tasks:
        if launches % FLOOR_EVERY == FLOOR_EVERY - 1:
            have = {task["tech"] for task in tasks}
            floor = min(have, key=lambda tech: (picked[tech], TECHNIQUES.index(tech)))
            index = min((i for i, task in enumerate(tasks) if task["tech"] == floor),
                        key=lambda i: (tasks[i]["item"]["pass"], tasks[i]["item"]["key"], i))
        else:
            index = max(range(len(tasks)),
                        key=lambda i: (priority(tasks[i]), -tasks[i]["item"]["key"], -i))
        task = tasks.pop(index)
        tech, item = task["tech"], task["item"]
        launches += 1
        picked[tech] += 1
        gain, seconds, counts = 0, 0.0, {}
        for cohort in TASK_RUNS[tech]:
            run = counts.get(cohort, 0)
            counts[cohort] = run + 1
            name = trial_name(item, cohort, run)
            trial = yield name, item, cohort
            gain += trial["new_observation_keys"]
            seconds += trial["process_seconds"]
            for snap in trial.get("snapshots", ()):
                snapshot(snap, name)
        seconds = max(seconds, 0.1)
        expected, got = regions.get(region(task), (0.0, 0))
        regions[region(task)] = (expected + rate(task) * seconds, got + gain)
        bucket = (tech, item["pass"] != 0, score_bucket(item["score"]))
        keys, spent = stats.get(bucket, (0, 0.0))
        stats[bucket] = (keys + gain, spent + seconds)
        # An item that still gives is played again with other seeds.
        if again and gain >= again and item["pass"] + 1 < plays:
            add({**item, "pass": item["pass"] + 1, "score": gain}, (tech,))


def idle_queued(config, idle):
    """The idle runs whose snapshots join the queue (see IDLE_RUNS)."""
    return idle if config["limits"].get("idle_snapshots", True) else ()


def campaign(config, baseline, idle=(), cut_scores=None):
    """The trial queue, as deepeel's campaign runs it. Yields (name, item,
    cohort) and takes each finished trial back through send(); the same walk
    drives a run and its audit, so the queue is rederived from receipts.

    Schedule "deepeel" is weighted_campaign. Schedule "cohorts" (experiments
    made before it): items start as the baseline's cuts, in order, each run
    once per cohort. A trial's snapshots (chunks that found deep_min_keys or
    more) join the back of the queue as new items; an item whose trials
    together found again_min_keys or more is queued again with fresh seeds
    (its next pass), up to max_plays plays."""
    limits = config["limits"]
    if limits.get("schedule", "cohorts") == "deepeel":
        yield from weighted_campaign(config, baseline, idle, cut_scores or {})
        return
    again = limits.get("again_min_keys", 0)
    plays = limits.get("max_plays", 1)
    queue = deque({"id": index, "pass": 0, "seed": seed, "origin": "baseline"}
                  for index, seed in enumerate(baseline["checkpoints"]))
    for trial in idle_queued(config, idle):
        for snapshot in trial.get("snapshots", ()):
            queue.append({"id": len(queue), "pass": 0, "seed": snapshot, "origin": trial["name"]})
    next_id = len(queue)
    while queue:
        item = queue.popleft()
        found = 0
        for cohort in COHORTS:
            for index in range(limits["trials_per_cohort"]):
                name = trial_name(item, cohort, index)
                trial = yield name, item, cohort
                found += trial["new_observation_keys"]
                for snapshot in trial.get("snapshots", ()):
                    if next_id < MAX_QUEUE_ITEMS:
                        queue.append({"id": next_id, "pass": 0, "seed": snapshot, "origin": name})
                        next_id += 1
        if again and found >= again and item["pass"] + 1 < plays:
            queue.append({**item, "pass": item["pass"] + 1})


def seed_for(config, name):
    return int.from_bytes(hashlib.sha256(
        f"{config['random_seed']}:{name}".encode("ascii")).digest()[:8], "little")


def script_digest(runs):
    result = hashlib.sha256()
    for line in script_lines(runs):
        result.update(line.encode("ascii"))
    return result.hexdigest()


def validate_baseline(root, config, timeline, receipt):
    claim = read_json(root / "receipts/baseline.claim.json")
    limits = config["limits"]
    frames = limits["baseline_frames"]
    cuts = {0, frames, *range(limits["checkpoint_frames"], frames, limits["checkpoint_frames"])}
    expected = timeline.slice_runs(0, frames) + movie_lookahead(config, timeline, frames)
    if (claim["frames"] != frames or claim["checkpoint_every"] != limits["checkpoint_frames"]
            or claim["seed"] is not None or claim["input"]["sha256"] != script_digest(expected)
            or {row["frame"] for row in receipt["checkpoints"]} != cuts):
        raise ValueError("Baseline differs from original configuration/timeline/cut schedule")


def snapshot_record(config, seed, total, checkpoint, fresh):
    """A chunk end saved as a new item; the weighted schedule also keeps what
    the chunk found there, its score."""
    record = {"frame": seed["frame"] + total, "artifact": checkpoint}
    if config["limits"].get("schedule", "cohorts") == "deepeel":
        record["found"] = len(fresh)
    return record


def validate_trial(root, config, timeline, name, seed, cohort, known):
    """Rederive completed-trial claims from all original launches and captures."""
    trial = read_json(root / "receipts" / (name + ".json"))
    claims = sorted((root / "receipts").glob(name + "-*.claim.json"))
    names = [f"{name}-{index:05d}" for index in range(len(claims))]
    actual_names = [path.name.removesuffix(".claim.json") for path in claims]
    if trial.get("chunks") != names or actual_names != names:
        raise ValueError(f"{name}: trial omits/reorders original launch claims")
    total = last_new = new_count = 0
    active = 0.0
    checkpoint = seed["artifact"]
    limits = config["limits"]
    rules = trial_rules(config, cohort)
    deep = limits.get("deep_min_keys", 0)
    snapshots = []
    random_seed = seed_for(config, name)
    for index, chunk in enumerate(names):
        receipt, profile = validate_receipt(root, config, chunk)
        claim = read_json(root / "receipts" / (chunk + ".claim.json"))
        take = min(limits["chunk_frames"], rules["max"] - total)
        if take < 1:
            raise ValueError("Trial continued beyond its frame cap")
        expected = trial_inputs(config, timeline, cohort, random_seed, total, take)
        expected += trial_lookahead(config, timeline, cohort, random_seed, total + take)
        if (claim["frames"] != take or claim["seed"] != checkpoint or claim["checkpoint_every"] != 0
                or claim["input"]["sha256"] != script_digest(expected)):
            raise ValueError(f"{name}: chunk differs from original schedule, inputs or seed chain")
        fresh = observed_keys(profile) - known
        known.update(fresh)
        total += take
        active += receipt["process_seconds"]
        if fresh:
            new_count += len(fresh)
            last_new = total
        checkpoint = final_checkpoint(receipt)
        if deep and len(fresh) >= deep:
            snapshots.append(snapshot_record(config, seed, total, checkpoint, fresh))
        stagnant = (total >= rules["min"] and active >= limits["min_wall_seconds"]
                    and total - last_new >= rules["stall"])
        if index + 1 < len(names) and (total >= rules["max"] or stagnant):
            raise ValueError("Trial continued after its stopping condition")
    wall = trial.get("wall_seconds")
    if type(wall) not in (int, float) or not math.isfinite(wall) or wall < active:
        raise ValueError("Invalid retained trial wall time")
    if total >= rules["max"]:
        reason = "max_frames"
    elif wall >= rules["wall"]:
        reason = "max_wall_seconds"
    elif (total >= rules["min"] and active >= limits["min_wall_seconds"]
          and total - last_new >= rules["stall"]):
        reason = "stagnation"
    else:
        raise ValueError("Trial has no evidence for a completed stopping condition")
    expected = dict(name=name, seed_frame=seed["frame"], cohort=cohort,
                    random_seed=random_seed, frames=total, new_observation_keys=new_count,
                    stop_reason=reason, process_seconds=active,
                    minimum_frames_met=total >= rules["min"],
                    minimum_wall_met=active >= limits["min_wall_seconds"])
    if any(trial.get(key) != value for key, value in expected.items()):
        raise ValueError(f"{name}: summary differs from original raw evidence")
    if trial.get("snapshots", []) != snapshots:
        raise ValueError(f"{name}: snapshots differ from the raw chunk evidence")
    return trial


def run_trial(root, config, timeline, name, item, cohort, known):
    """One trial from one queue item: chunks until max frames, wall cap or
    stagnation, saving a snapshot after any chunk that finds deep_min_keys."""
    limits = config["limits"]
    rules = trial_rules(config, cohort)
    seed = item["seed"]
    deep = limits.get("deep_min_keys", 0)
    total = 0
    last_new = 0
    active = 0.0
    new_count = 0
    chunks = []
    snapshots = []
    checkpoint = seed["artifact"]
    start = time.monotonic()
    trial_seed = seed_for(config, name)
    while True:
        elapsed = time.monotonic() - start
        if elapsed >= rules["wall"]:
            reason = "max_wall_seconds"
            break
        take = min(limits["chunk_frames"], rules["max"] - total)
        runs = trial_inputs(config, timeline, cohort, trial_seed, total, take)
        chunk_name = name + f"-{len(chunks):05d}"
        receipt, profile = execute_chunk(root, config, chunk_name, runs, seed=checkpoint,
            timeout=min(limits["process_timeout"], rules["wall"] - elapsed),
            deadline=start + rules["wall"],
            lookahead=trial_lookahead(config, timeline, cohort, trial_seed, total + take))
        fresh = observed_keys(profile) - known
        known.update(fresh)
        total += take
        active += receipt["process_seconds"]
        if fresh:
            new_count += len(fresh)
            last_new = total
        chunks.append(chunk_name)
        checkpoint = final_checkpoint(receipt)
        if deep and len(fresh) >= deep:
            snapshots.append(snapshot_record(config, seed, total, checkpoint, fresh))
        write_gap_report(root, config, profile, chunk_name)
        if total >= rules["max"]:
            reason = "max_frames"
            break
        if time.monotonic() - start >= rules["wall"]:
            reason = "max_wall_seconds"
            break
        if (total >= rules["min"] and active >= limits["min_wall_seconds"]
                and total - last_new >= rules["stall"]):
            reason = "stagnation"
            break
    trial = dict(name=name, seed_frame=seed["frame"], cohort=cohort,
                 random_seed=trial_seed, chunks=chunks, frames=total,
                 new_observation_keys=new_count, stop_reason=reason,
                 process_seconds=active, wall_seconds=time.monotonic() - start,
                 minimum_frames_met=total >= rules["min"],
                 minimum_wall_met=active >= limits["min_wall_seconds"],
                 item=item["id"], origin=item["origin"], snapshots=snapshots,
                 wall_clock_scope="Sum of child process lifetimes, including startup/shutdown; not accelerated guest time.")
    trial["pass"] = item["pass"]
    write_json(root / "receipts" / (name + ".json"), trial)
    return trial


def idle_enabled(config, timeline, prefix):
    """Boot attract needs only power-on; deepeel runs the post-movie phase from
    each movie's end state, so only a full baseline has one. Experiments made
    before a run existed lack its limits and skip it."""
    limits = config["limits"]
    if not limits.get(prefix + "_max_frames"):
        return False
    return prefix == "boot" or limits["baseline_frames"] == timeline.frame_count


def idle_item(baseline, prefix):
    pick = min if prefix == "boot" else max
    seed = pick(baseline["checkpoints"], key=lambda row: row["frame"])
    return {"id": -1, "pass": 0, "seed": seed, "origin": "power-on" if prefix == "boot" else "baseline end"}


def post_movie_enabled(config, timeline):
    return idle_enabled(config, timeline, "post")


def post_movie_item(baseline):
    return idle_item(baseline, "post")


def cut_scores(stagnation):
    """A cut's score: keys the movie found in the segment ending at it."""
    return {row["to"]: row["new_keys"] for row in stagnation["segments"]}


def idle_runs(root, config, timeline, baseline, known, *, run=False, max_trials=None):
    """The no-input runs, in order, before the queue. Returns (finished
    trials, all_done); a missing one stops the walk."""
    done = []
    for name, cohort, prefix in IDLE_RUNS:
        if not idle_enabled(config, timeline, prefix):
            continue
        item = idle_item(baseline, prefix)
        if (root / "receipts" / (name + ".json")).is_file():
            trial = validate_trial(root, config, timeline, name, item["seed"], cohort, known)
        elif any((root / "receipts").glob(name + "-*.claim.json")):
            raise RuntimeError(f"Interrupted {name} run; inspect evidence and start a new experiment")
        elif run and (max_trials is None or max_trials > 0):
            trial = run_trial(root, config, timeline, name, item, cohort, known)
            print(json.dumps({name: trial["frames"], "new_keys": trial["new_observation_keys"],
                              "snapshots": len(trial["snapshots"]), "stop": trial["stop_reason"]}), flush=True)
        else:
            return done, False
        done.append(trial)
    return done, True


def idle_summary(trial):
    if trial is None:
        return "not_run"
    return ({key: trial[key] for key in ("frames", "new_observation_keys", "stop_reason")}
            | {"snapshots": len(trial["snapshots"])})


def run_experiment(root, *, max_trials=None):
    root = Path(root).resolve()
    config, timeline = open_experiment(root)
    limits = config["limits"]
    if max_trials is not None:
        positive(max_trials, "max_trials", 1_000_000, zero=True)
    if (root / "receipts/baseline.result.json").is_file():
        audit_experiment(root)
        baseline, baseline_profile = validate_receipt(root, config, "baseline")
    else:
        baseline, baseline_profile = execute_chunk(root, config, "baseline",
            timeline.slice_runs(0, limits["baseline_frames"]), checkpoint_every=limits["checkpoint_frames"],
            extra_env={"SNESRECOMP_NMI_PC_TRACE": "{run}/nmipc.csv"} if config.get("sync_reference") else None,
            lookahead=movie_lookahead(config, timeline, limits["baseline_frames"]))
        write_gap_report(root, config, baseline_profile, "baseline")
    sync = None
    if config.get("sync_reference"):
        sync = sync_report(root, config)
        write_once(root / "receipts/baseline.sync.json", sync)
    validate_baseline(root, config, timeline, baseline)
    known = observed_keys(baseline_profile)
    # Qualify checkpoint continuation against the actual baseline's next cut.
    # This is an internal same-build test, not foreign-core synchronization.
    segments = []
    if config["verify_checkpoints"]:
        cuts = sorted(baseline["checkpoints"], key=lambda row: row["frame"])
        for index, (seed, target) in enumerate(zip(cuts, cuts[1:])):
            name = f"verify-{index:05d}"
            if (root / "receipts" / (name + ".result.json")).is_file():
                checked, segment_profile = validate_receipt(root, config, name)
            else:
                checked, segment_profile = execute_chunk(root, config, name,
                    timeline.slice_runs(seed["frame"], target["frame"] - seed["frame"]), seed=seed["artifact"],
                    lookahead=movie_lookahead(config, timeline, target["frame"]))
            if final_checkpoint(checked)["sha256"] != target["artifact"]["sha256"]:
                raise RuntimeError(f"{name}: checkpoint continuation diverged from baseline; inspect retained evidence")
            segments.append((seed["frame"], target["frame"], observed_keys(segment_profile)))
    stagnation = stagnation_report(limits, segments)
    write_once(root / "receipts/baseline.stagnation.json", stagnation)
    idle, idle_done = idle_runs(root, config, timeline, baseline, known, run=True, max_trials=max_trials)
    named = {trial["name"]: trial for trial in idle}
    completed = []
    launched = 0
    # The idle runs come first; nothing is queued before they finish.
    walk = campaign(config, baseline, idle, cut_scores(stagnation)) if idle_done else iter(())
    try:
        name, item, cohort = next(walk)
        while True:
            seed = item["seed"]
            result_path = root / "receipts" / (name + ".json")
            if result_path.is_file():
                trial = validate_trial(root, config, timeline, name, seed, cohort, known)
            else:
                if max_trials is not None and launched >= max_trials:
                    break
                # An interrupted trial is preserved and explicitly refused, never
                # silently overwritten/relabelled as completed on the next invocation.
                if any((root / "receipts").glob(name + "-*.claim.json")):
                    raise RuntimeError(f"Interrupted {name}; inspect evidence and start a new experiment")
                trial = run_trial(root, config, timeline, name, item, cohort, known)
                launched += 1
                print(json.dumps({"trial": name, "frames": trial["frames"], "new_keys":
                                  trial["new_observation_keys"], "snapshots": len(trial["snapshots"]),
                                  "stop": trial["stop_reason"]}), flush=True)
            completed.append(trial)
            name, item, cohort = walk.send(trial)
        queue_done = False
    except StopIteration:
        queue_done = True
    return {"format": FORMAT, "baseline_frames": baseline["frames"],
            "baseline_keys": len(observed_keys(baseline_profile)), "observation_keys": len(known),
            "completed_trials": len(completed), "queue_finished": queue_done,
            "snapshots_queued": sum(len(trial.get("snapshots", ())) for trial in completed),
            "requeued_trials": sum(1 for trial in completed if trial.get("pass", 0)),
            "boot_attract": idle_summary(named.get("boot-attract")),
            "post_movie": idle_summary(named.get("post-movie")),
            "schedule": limits.get("schedule", "cohorts"),
            "trials_by_cohort": {cohort: sum(1 for trial in completed if trial["cohort"] == cohort)
                                 for cohort in COHORTS},
            "keys_by_cohort": {cohort: sum(trial["new_observation_keys"] for trial in completed
                                           if trial["cohort"] == cohort) for cohort in COHORTS},
            "checkpoint_continuations_checked": config["verify_checkpoints"],
            "baseline_status": stagnation["status"], "baseline_meaning": stagnation["meaning"],
            "sync": sync["status"] if sync else "not_checked",
            "scope": config["scope"]}


def audit_experiment(root):
    root = Path(root).resolve()
    config, timeline = open_experiment(root)
    results = sorted((root / "receipts").glob("*.result.json"))
    admitted = set()
    for path in results:
        receipt = read_json(path)
        validate_receipt(root, config, receipt["name"])
        admitted.add(receipt["name"])
    pending = [path.name for path in (root / "receipts").glob("*.claim.json")
               if path.name.removesuffix(".claim.json") not in admitted]
    if pending:
        raise RuntimeError("Incomplete launch claims: " + ", ".join(sorted(pending)))
    baseline, profile = validate_receipt(root, config, "baseline")
    validate_baseline(root, config, timeline, baseline)
    known = observed_keys(profile)
    expected_trials = set()
    expected_runs = {"baseline"}
    segments, complete = [], True
    if config.get("sync_reference") and (root / "receipts/baseline.sync.json").is_file():
        write_once(root / "receipts/baseline.sync.json", sync_report(root, config))
    if config["verify_checkpoints"]:
        cuts = sorted(baseline["checkpoints"], key=lambda row: row["frame"])
        for index, (seed, target) in enumerate(zip(cuts, cuts[1:])):
            name = f"verify-{index:05d}"
            expected_runs.add(name)
            if name not in admitted:
                complete = False
            if name in admitted:
                receipt, segment_profile = validate_receipt(root, config, name)
                segments.append((seed["frame"], target["frame"], observed_keys(segment_profile)))
                claim = read_json(root / "receipts" / (name + ".claim.json"))
                runs = (timeline.slice_runs(seed["frame"], target["frame"] - seed["frame"])
                        + movie_lookahead(config, timeline, target["frame"]))
                if (claim["seed"] != seed["artifact"] or claim["input"]["sha256"] != script_digest(runs)
                        or final_checkpoint(receipt)["sha256"] != target["artifact"]["sha256"]):
                    raise ValueError("Checkpoint qualification differs from original baseline route")
    stagnation = stagnation_report(config["limits"], segments)
    if complete and (root / "receipts/baseline.stagnation.json").is_file():
        write_once(root / "receipts/baseline.stagnation.json", stagnation)
    idle, idle_done = idle_runs(root, config, timeline, baseline, known)
    for trial in idle:
        expected_runs.update(trial["chunks"])
    # Trials run strictly in queue order, so the walk stops at the first one
    # not yet run; anything retained beyond it is outside the schedule.
    walk = campaign(config, baseline, idle, cut_scores(stagnation)) if idle_done else iter(())
    try:
        name, item, cohort = next(walk)
        while True:
            path = root / "receipts" / (name + ".json")
            if not path.is_file():
                if any((root / "receipts").glob(name + "-*.claim.json")):
                    raise RuntimeError(f"Interrupted {name} has no completed trial receipt")
                break
            expected_trials.add(path.name)
            trial = validate_trial(root, config, timeline, name, item["seed"], cohort, known)
            expected_runs.update(trial["chunks"])
            name, item, cohort = walk.send(trial)
    except StopIteration:
        pass
    actual_trials = {path.name for path in (root / "receipts").glob("trial-*.json") if "." not in path.stem}
    if actual_trials - expected_trials:
        raise ValueError("Unexpected trial summary outside original schedule")
    if admitted - expected_runs:
        raise ValueError("Unexpected raw runs outside original schedule")
    return {"ok": True, "validated_runs": len(results), "scope": config["scope"]}


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    commands = parser.add_subparsers(dest="command", required=True)
    run = commands.add_parser("run", help="Create a fresh experiment, replay and explore")
    run.add_argument("recording", type=Path)
    run.add_argument("output", type=Path)
    run.add_argument("--rom", required=True, type=Path)
    run.add_argument("--host", required=True, type=Path)
    run.add_argument("--host-kind", choices=("reference", "desktop"), default="reference")
    run.add_argument("--host-arg", dest="host_args", action="append", default=[])
    run.add_argument("--dependency", dest="dependencies", action="append", default=[], type=Path)
    run.add_argument("--host-config", type=Path)
    run.add_argument("--baseline-frames", type=int)
    for name, default in (("checkpoint-frames", 300), ("trials-per-cohort", 1),
                          ("chunk-frames", 300), ("min-frames", 3600),
                          ("stagnation-frames", 600), ("max-frames", 36000), ("hold-frames", 8),
                          ("movie-stall-frames", MOVIE_STALL_FRAMES), ("deep-min-keys", DEEP_MIN_KEYS),
                          ("again-min-keys", AGAIN_MIN_KEYS), ("max-plays", MAX_PLAYS),
                          ("post-min-frames", POST_MIN_FRAMES), ("post-stall-frames", POST_STALL_FRAMES),
                          ("post-max-frames", POST_MAX_FRAMES), ("boot-min-frames", BOOT_MIN_FRAMES),
                          ("boot-stall-frames", BOOT_STALL_FRAMES), ("boot-max-frames", BOOT_MAX_FRAMES)):
        run.add_argument("--" + name, type=int, default=default)
    run.add_argument("--input-pattern", choices=PATTERNS, default="deepeel")
    run.add_argument("--schedule", choices=SCHEDULES, default="deepeel",
                     help="deepeel: yield-weighted random and splice tasks; cohorts: one trial per cohort per item")
    run.add_argument("--idle-snapshots", action="store_true",
                     help="Also queue snapshots from the no-input runs (boot attract, post-movie)")
    run.add_argument("--input-boundary", choices=("host-frame", "vblank-edge"), default="host-frame",
                     help="Where movie rows are installed; BizHawk BSNES movies need vblank-edge")
    run.add_argument("--sync-reference", type=Path,
                     help="Optional NMI trace (frame,PC,clock) of the recorder; reported, never required")
    for name, default in (("min-wall-seconds", 0), ("max-wall-seconds", 600), ("process-timeout", 120)):
        run.add_argument("--" + name, type=float, default=default)
    run.add_argument("--random-seed", type=int, default=1)
    run.add_argument("--skip-checkpoint-verification", action="store_true")
    run.add_argument("--max-trials", type=int)
    resume = commands.add_parser("resume", help="Audit retained runs and continue completed-trial scheduling")
    resume.add_argument("output", type=Path)
    resume.add_argument("--max-trials", type=int)
    check = commands.add_parser("audit", help="Recheck input/build and all raw artifact hashes")
    check.add_argument("output", type=Path)
    args = parser.parse_args(argv)
    try:
        if args.command == "run":
            options = vars(args).copy()
            for key in ("command", "recording", "output", "rom", "host", "max_trials", "skip_checkpoint_verification"):
                options.pop(key)
            options["verify_checkpoints"] = not args.skip_checkpoint_verification
            initialize(args.output, args.recording, args.rom, args.host, **options)
        if args.command in ("run", "resume"):
            result = run_experiment(args.output, max_trials=args.max_trials)
        else:
            result = audit_experiment(args.output)
        print(json.dumps(result, sort_keys=True))
        return 0
    except (OSError, ValueError, RuntimeError, KeyError, StopIteration) as error:
        print(json.dumps({"ok": False, "error": str(error)}), file=sys.stderr)
        return 2


if __name__ == "__main__":
    raise SystemExit(main())
