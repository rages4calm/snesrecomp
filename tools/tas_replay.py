#!/usr/bin/env python3
"""Replay source-bound TAS inputs, then explore from same-build checkpoints.

The controller supplies ordinary controller inputs only. Coverage is evidence
of observed fallback work, not permission to promote generated code. Each
chunk uses a fresh process and a genuine checkpoint; no foreign state is read.
"""
from __future__ import annotations

import argparse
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
from tools.tas_inputs import (Timeline, export_script, generate_runs,
                              load_recording, script_lines, write_recording)
from v2.coverage_profile import load_profiles, row_key

FORMAT = "snes-tas-discovery-1"
COHORTS = ("random", "recorded_segments", "random_no_menu")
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


def bound_inputs(config):
    for pin in [config["rom"], config["host"], *config["dependencies"]]:
        check_pin(pin)
    if config.get("host_config"):
        check_pin(config["host_config"])


def initialize(root, recording_path, rom, host, *, host_kind="reference", host_args=(),
               dependencies=(), host_config=None, baseline_frames=None,
               checkpoint_frames=600, trials_per_cohort=4, chunk_frames=300,
               min_frames=600, stagnation_frames=600, max_frames=3600,
               min_wall_seconds=0, max_wall_seconds=300, process_timeout=120,
               hold_frames=30, random_seed=1, verify_checkpoints=True):
    root = Path(root).resolve()
    value = load_recording(recording_path, rom)
    timeline = Timeline(value)
    limits = dict(baseline_frames=timeline.frame_count if baseline_frames is None else baseline_frames,
                  checkpoint_frames=checkpoint_frames, trials_per_cohort=trials_per_cohort,
                  chunk_frames=chunk_frames, min_frames=min_frames,
                  stagnation_frames=stagnation_frames, max_frames=max_frames,
                  min_wall_seconds=min_wall_seconds, max_wall_seconds=max_wall_seconds,
                  process_timeout=process_timeout, hold_frames=hold_frames)
    validate_limits(limits)
    positive(random_seed, "random_seed", (1 << 64) - 1, zero=True)
    if limits["baseline_frames"] > timeline.frame_count:
        raise ValueError("Baseline exceeds the recording")
    cuts = 2 + (limits["baseline_frames"] - 1) // checkpoint_frames
    if cuts > 1001 or cuts * len(COHORTS) * trials_per_cohort > 100_000:
        raise ValueError("Experiment exceeds 1001 checkpoints or 100000 trials; use a larger checkpoint interval")
    if host_kind not in ("reference", "desktop"):
        raise ValueError("Unknown host kind")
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
                  scope="Input discovery only; no foreign-core TAS sync, completion, hardware or native qualification.")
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


def execute_chunk(root, config, name, runs, *, seed=None, checkpoint_every=0, timeout=None, deadline=None):
    """Retain a launch claim before starting; any exception leaves a failed case."""
    bound_inputs(config)
    frames = sum(row["frames"] for row in runs)
    positive(frames, "chunk frames")
    script = root / "inputs" / (name + ".txt")
    export_script(runs, script)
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
           "SDL_VIDEODRIVER": "dummy"}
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


def trial_schedule(baseline, count):
    for seed_index, seed in enumerate(baseline["checkpoints"]):
        for cohort in COHORTS:
            for trial in range(count):
                yield seed_index, seed, cohort, trial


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
    expected = timeline.slice_runs(0, frames)
    if (claim["frames"] != frames or claim["checkpoint_every"] != limits["checkpoint_frames"]
            or claim["seed"] is not None or claim["input"]["sha256"] != script_digest(expected)
            or {row["frame"] for row in receipt["checkpoints"]} != cuts):
        raise ValueError("Baseline differs from original configuration/timeline/cut schedule")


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
    random_seed = seed_for(config, name)
    for index, chunk in enumerate(names):
        receipt, profile = validate_receipt(root, config, chunk)
        claim = read_json(root / "receipts" / (chunk + ".claim.json"))
        take = min(limits["chunk_frames"], limits["max_frames"] - total)
        if take < 1:
            raise ValueError("Trial continued beyond its frame cap")
        expected = generate_runs(timeline, cohort, random_seed, total, take, limits["hold_frames"])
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
        stagnant = (total >= limits["min_frames"] and active >= limits["min_wall_seconds"]
                    and total - last_new >= limits["stagnation_frames"])
        if index + 1 < len(names) and (total >= limits["max_frames"] or stagnant):
            raise ValueError("Trial continued after its stopping condition")
    wall = trial.get("wall_seconds")
    if type(wall) not in (int, float) or not math.isfinite(wall) or wall < active:
        raise ValueError("Invalid retained trial wall time")
    if total >= limits["max_frames"]:
        reason = "max_frames"
    elif wall >= limits["max_wall_seconds"]:
        reason = "max_wall_seconds"
    elif (total >= limits["min_frames"] and active >= limits["min_wall_seconds"]
          and total - last_new >= limits["stagnation_frames"]):
        reason = "stagnation"
    else:
        raise ValueError("Trial has no evidence for a completed stopping condition")
    expected = dict(name=name, seed_frame=seed["frame"], cohort=cohort,
                    random_seed=random_seed, frames=total, new_observation_keys=new_count,
                    stop_reason=reason, process_seconds=active,
                    minimum_frames_met=total >= limits["min_frames"],
                    minimum_wall_met=active >= limits["min_wall_seconds"])
    if any(trial.get(key) != value for key, value in expected.items()):
        raise ValueError(f"{name}: summary differs from original raw evidence")
    return trial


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
            timeline.slice_runs(0, limits["baseline_frames"]), checkpoint_every=limits["checkpoint_frames"])
        write_gap_report(root, config, baseline_profile, "baseline")
    validate_baseline(root, config, timeline, baseline)
    known = observed_keys(baseline_profile)
    # Qualify checkpoint continuation against the actual baseline's next cut.
    # This is an internal same-build test, not foreign-core synchronization.
    if config["verify_checkpoints"]:
        cuts = sorted(baseline["checkpoints"], key=lambda row: row["frame"])
        for index, (seed, target) in enumerate(zip(cuts, cuts[1:])):
            name = f"verify-{index:05d}"
            if (root / "receipts" / (name + ".result.json")).is_file():
                checked, _ = validate_receipt(root, config, name)
            else:
                checked, _ = execute_chunk(root, config, name,
                    timeline.slice_runs(seed["frame"], target["frame"] - seed["frame"]), seed=seed["artifact"])
            if final_checkpoint(checked)["sha256"] != target["artifact"]["sha256"]:
                raise RuntimeError(f"{name}: checkpoint continuation diverged from baseline; inspect retained evidence")
    completed = []
    launched = 0
    for seed_index, seed, cohort, index in trial_schedule(baseline, limits["trials_per_cohort"]):
        name = f"trial-{seed_index:05d}-{cohort}-{index:03d}"
        result_path = root / "receipts" / (name + ".json")
        if result_path.is_file():
            trial = validate_trial(root, config, timeline, name, seed, cohort, known)
            completed.append(trial)
            continue
        if max_trials is not None and launched >= max_trials:
            break
        # An interrupted trial is preserved and explicitly refused, never
        # silently overwritten/relabelled as completed on the next invocation.
        if any((root / "receipts").glob(name + "-*.claim.json")):
            raise RuntimeError(f"Interrupted {name}; inspect evidence and start a new experiment")
        total = 0
        last_new = 0
        active = 0.0
        new_count = 0
        chunks = []
        checkpoint = seed["artifact"]
        start = time.monotonic()
        trial_seed = seed_for(config, name)
        while True:
            elapsed = time.monotonic() - start
            if elapsed >= limits["max_wall_seconds"]:
                reason = "max_wall_seconds"
                break
            take = min(limits["chunk_frames"], limits["max_frames"] - total)
            runs = generate_runs(timeline, cohort, trial_seed, total, take, limits["hold_frames"])
            chunk_name = name + f"-{len(chunks):05d}"
            receipt, profile = execute_chunk(root, config, chunk_name, runs, seed=checkpoint,
                timeout=min(limits["process_timeout"], limits["max_wall_seconds"] - elapsed),
                deadline=start + limits["max_wall_seconds"])
            fresh = observed_keys(profile) - known
            known.update(fresh)
            total += take
            active += receipt["process_seconds"]
            if fresh:
                new_count += len(fresh)
                last_new = total
            chunks.append(chunk_name)
            checkpoint = final_checkpoint(receipt)
            write_gap_report(root, config, profile, chunk_name)
            if total >= limits["max_frames"]:
                reason = "max_frames"
                break
            if time.monotonic() - start >= limits["max_wall_seconds"]:
                reason = "max_wall_seconds"
                break
            if (total >= limits["min_frames"] and active >= limits["min_wall_seconds"]
                    and total - last_new >= limits["stagnation_frames"]):
                reason = "stagnation"
                break
        trial = dict(name=name, seed_frame=seed["frame"], cohort=cohort,
                     random_seed=trial_seed, chunks=chunks, frames=total,
                     new_observation_keys=new_count, stop_reason=reason,
                     process_seconds=active, wall_seconds=time.monotonic() - start,
                     minimum_frames_met=total >= limits["min_frames"],
                     minimum_wall_met=active >= limits["min_wall_seconds"],
                     wall_clock_scope="Sum of child process lifetimes, including startup/shutdown; not accelerated guest time.")
        write_json(result_path, trial)
        completed.append(trial)
        launched += 1
        print(json.dumps({"trial": name, "frames": total, "new_keys": new_count, "stop": reason}), flush=True)
    return {"format": FORMAT, "baseline_frames": baseline["frames"],
            "baseline_keys": len(observed_keys(baseline_profile)), "observation_keys": len(known),
            "completed_trials": len(completed),
            "total_trials": len(baseline["checkpoints"]) * len(COHORTS) * limits["trials_per_cohort"],
            "checkpoint_continuations_checked": config["verify_checkpoints"],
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
    if config["verify_checkpoints"]:
        cuts = sorted(baseline["checkpoints"], key=lambda row: row["frame"])
        for index, (seed, target) in enumerate(zip(cuts, cuts[1:])):
            name = f"verify-{index:05d}"
            expected_runs.add(name)
            if name in admitted:
                receipt, _ = validate_receipt(root, config, name)
                claim = read_json(root / "receipts" / (name + ".claim.json"))
                runs = timeline.slice_runs(seed["frame"], target["frame"] - seed["frame"])
                if (claim["seed"] != seed["artifact"] or claim["input"]["sha256"] != script_digest(runs)
                        or final_checkpoint(receipt)["sha256"] != target["artifact"]["sha256"]):
                    raise ValueError("Checkpoint qualification differs from original baseline route")
    for seed_index, seed, cohort, index in trial_schedule(baseline, config["limits"]["trials_per_cohort"]):
        name = f"trial-{seed_index:05d}-{cohort}-{index:03d}"
        path = root / "receipts" / (name + ".json")
        expected_trials.add(path.name)
        if path.is_file():
            trial = validate_trial(root, config, timeline, name, seed, cohort, known)
            expected_runs.update(trial["chunks"])
        elif any((root / "receipts").glob(name + "-*.claim.json")):
            raise RuntimeError(f"Interrupted {name} has no completed trial receipt")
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
    for name, default in (("checkpoint-frames", 600), ("trials-per-cohort", 4),
                          ("chunk-frames", 300), ("min-frames", 600),
                          ("stagnation-frames", 600), ("max-frames", 3600), ("hold-frames", 30)):
        run.add_argument("--" + name, type=int, default=default)
    for name, default in (("min-wall-seconds", 0), ("max-wall-seconds", 300), ("process-timeout", 120)):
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
