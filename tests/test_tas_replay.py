"""Controller admission, stop conditions and evidence; no game ROM fixtures."""
import hashlib
import json
from pathlib import Path
import shutil
import struct

import pytest

from tools import tas_replay as replay
from tools.tas_inputs import make_recording, write_recording


@pytest.fixture
def experiment_inputs(tmp_path):
    rom = tmp_path / "authored.sfc"
    rom.write_bytes(bytes(32768))
    host = tmp_path / "fixture-host"
    host.write_bytes(b"authored host identity, no executable needed in unit test")
    recording = tmp_path / "input.json"
    write_recording(make_recording(rom, [{"frames": 2, "masks": [1]},
                                        {"frames": 2, "masks": [128]}]), recording)
    return rom, host, recording


def init(tmp_path, inputs, **options):
    rom, host, recording = inputs
    root = tmp_path / "experiment"
    replay.initialize(root, recording, rom, host, checkpoint_frames=2,
                      trials_per_cohort=1, chunk_frames=2, min_frames=2,
                      stagnation_frames=2, max_frames=6, hold_frames=1, **options)
    return root


@pytest.fixture
def host(monkeypatch):
    calls = []

    def run(case, directory):
        calls.append(case)
        directory.mkdir()
        for source, name in case["copies"].items():
            shutil.copyfile(source, directory / name)
        for name, text in case["files"].items():
            target = directory / name
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_text(text)
        args = case["command"]
        count = int(args[args.index("--exit-at-frame") + 1])
        interval = int(case["env"]["SNESRECOMP_TAS_CHECKPOINT_EVERY"])
        absolute, state = struct.unpack("<QQ", (directory / "start.sav").read_bytes()) if (directory / "start.sav").exists() else (0, 0)
        checkpoints = []

        def save(frame):
            name = f"checkpoint_{frame:09d}.sav"
            (directory / name).write_bytes(struct.pack("<QQ", absolute, state))
            checkpoints.append(dict(frame=frame, path=name))

        save(0)
        # Independent script decoder. This models a tiny input-responsive host,
        # while the separate compiled-reference test executes real 65816 code.
        bits = dict(B=1, Y=2, SELECT=4, START=8, UP=16, DOWN=32,
                    LEFT=64, RIGHT=128, A=256, X=512, L=1024, R=2048)
        changes = {}
        for line in (directory / "input.txt").read_text().splitlines():
            line = line.partition("#")[0].strip()
            if not line:
                continue
            frame, text = line.split(maxsplit=1)
            text = text.split(":")[-1]
            changes.setdefault(int(frame), []).append(sum(bits.get(word, 0) for word in text.split("+")))
        mask = 0
        for frame in range(1, count + 1):
            if frame in changes:
                mask = changes[frame][0]
            state = (state + mask + 1) & ((1 << 64) - 1)
            absolute += 1
            if interval and frame % interval == 0 or frame == count:
                save(frame)
        summary = dict(schema="snesrecomp tas session v1", completed_frames=count,
                       requested_frames=count, success=True, checkpoints=checkpoints)
        (directory / "tas-session.json").write_text(json.dumps(summary))
        identity = dict(rom_sha256=case["rom_sha256"], build_digest=replay.digest(args[0]),
                        mapper="lorom", module_id="fixture")
        coverage = dict(schema="snesrecomp tier2 coverage v2", identity=identity,
                        capture_id=directory.name, checkpoint_complete=True, sequence=1,
                        capture_scope="instruction_costs_only", costs=[dict(
                            record_kind="instruction", target_pc24=0x8000, entry_mx="M1X1",
                            emulation=1, interpreted_instructions=count, guest_cycles=count * 3)])
        (directory / "coverage.json").write_text(json.dumps(coverage))
        (directory / "run.log").write_text("fixture host completed\n")
        result = dict(returncode=0, warnings=[], seconds=0.25)
        (directory / "result.json").write_text(json.dumps(result))
        return result

    monkeypatch.setattr(replay, "run_case", run)
    return calls


def test_baseline_cuts_continuations_cohorts_and_resume(tmp_path, experiment_inputs, host):
    root = init(tmp_path, experiment_inputs)
    first = replay.run_experiment(root, max_trials=3)
    assert first["baseline_frames"] == 4
    assert first["total_trials"] == 9  # three seeds, three cohorts
    assert first["completed_trials"] == 3
    assert first["checkpoint_continuations_checked"]
    # Baseline plus two checked continuations, then one stagnant chunk per trial.
    assert len(host) == 6
    trials = [replay.read_json(path) for path in sorted((root / "receipts").glob("trial-*.json"))
              if "." not in path.stem]
    assert len(trials) == 3
    assert {value["cohort"] for value in trials} == set(replay.COHORTS)
    assert all(value["stop_reason"] == "stagnation" and value["frames"] == 2 for value in trials)
    assert replay.audit_experiment(root)["ok"]
    old_calls = len(host)
    final = replay.run_experiment(root, max_trials=0)
    assert final["completed_trials"] == 3 and len(host) == old_calls


def test_wall_minimum_does_not_use_accelerated_guest_time(tmp_path, experiment_inputs, host):
    root = init(tmp_path, experiment_inputs, min_wall_seconds=1)
    replay.run_experiment(root, max_trials=1)
    trial = replay.read_json(root / "receipts/trial-00000-random-000.json")
    # Three 0.25s processes hit the six-frame cap before the wall minimum.
    assert trial["stop_reason"] == "max_frames"
    assert trial["frames"] == 6 and trial["minimum_frames_met"]
    assert trial["minimum_wall_met"] is False


def test_modified_inputs_or_evidence_refuse_resume(tmp_path, experiment_inputs, host):
    root = init(tmp_path, experiment_inputs)
    replay.run_experiment(root, max_trials=0)
    (root / "runs/baseline/checkpoint_000000004.sav").write_bytes(b"changed")
    with pytest.raises(ValueError, match="Evidence changed"):
        replay.run_experiment(root, max_trials=0)
    with pytest.raises(ValueError, match="Evidence changed"):
        replay.audit_experiment(root)


def test_changed_host_and_controller_owned_flags_are_refused(tmp_path, experiment_inputs):
    root = init(tmp_path, experiment_inputs)
    experiment_inputs[1].write_bytes(b"new build")
    with pytest.raises(ValueError, match="Bound input changed"):
        replay.open_experiment(root)
    with pytest.raises(ValueError, match="Controller-owned"):
        replay.initialize(tmp_path / "other", experiment_inputs[2], experiment_inputs[0],
                          experiment_inputs[1], host_args=["--load-state=owner.sav"])


def test_interrupted_launch_and_failed_host_never_become_success(tmp_path, experiment_inputs, host, monkeypatch):
    root = init(tmp_path, experiment_inputs)
    replay.run_experiment(root, max_trials=0)
    (root / "receipts/trial-00000-random-000-00000.claim.json").write_text("{}")
    with pytest.raises(RuntimeError, match="Interrupted"):
        replay.run_experiment(root, max_trials=1)
    with pytest.raises(RuntimeError, match="Incomplete launch"):
        replay.audit_experiment(root)


def test_exact_raw_transfer_keys_do_not_collapse_modes_or_processors():
    from v2.coverage_profile import CoverageProfile
    rows = [dict(record_kind="instruction", processor=processor, target_pc24=pc,
                 entry_mx=mx, emulation=e, interpreted_instructions=1)
            for processor, pc, mx, e in (("snes_cpu", 0x808000, "M1X1", 0),
                                         ("snes_cpu", 0x008000, "M1X1", 0),
                                         ("snes_cpu", 0x808000, "M0X1", 0),
                                         ("snes_cpu", 0x808000, "M1X1", 1),
                                         ("sa1", 0x808000, "M1X1", 0))]
    assert len(replay.observed_keys(CoverageProfile(costs=rows))) == 5


@pytest.mark.parametrize("changes", [dict(min_frames=10, max_frames=5),
    dict(max_wall_seconds=0), dict(min_wall_seconds=float("nan")), dict(chunk_frames=True)])
def test_invalid_limits_reject_before_creating_output(tmp_path, experiment_inputs, changes):
    options = dict(baseline_frames=4, checkpoint_frames=2, trials_per_cohort=1,
                   chunk_frames=2, min_frames=2, stagnation_frames=2, max_frames=6,
                   hold_frames=1, min_wall_seconds=0, max_wall_seconds=30, process_timeout=10)
    options.update(changes)
    with pytest.raises(ValueError):
        replay.initialize(tmp_path / "invalid", experiment_inputs[2], experiment_inputs[0],
                          experiment_inputs[1], **options)
    assert not (tmp_path / "invalid").exists()
