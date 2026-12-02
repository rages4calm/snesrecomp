"""Controller admission, stop conditions and evidence; no game ROM fixtures."""
import hashlib
import json
from pathlib import Path
import shutil
import struct
import os
import zipfile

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


@pytest.fixture(autouse=True)
def no_post_movie_by_default(monkeypatch):
    # The fixture movies are 4 frames; deepeel's 216000-frame post-movie cap
    # would dominate every test. The post-movie test turns it on explicitly;
    # likewise the boot attract run.
    monkeypatch.setattr(replay, "POST_MAX_FRAMES", 0)
    monkeypatch.setattr(replay, "BOOT_MAX_FRAMES", 0)


def init(tmp_path, inputs, **options):
    rom, host, recording = inputs
    root = tmp_path / "experiment"
    options.setdefault("schedule", "cohorts")  # the fixed queue; the weighted one has its own tests
    replay.initialize(root, recording, rom, host, checkpoint_frames=2,
                      trials_per_cohort=1, chunk_frames=2, min_frames=2,
                      stagnation_frames=2, max_frames=6, hold_frames=1, **options)
    return root


@pytest.fixture
def host(monkeypatch):
    calls = []
    clock = [100.0]
    monkeypatch.setattr(replay.time, "monotonic", lambda: clock[0])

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
        clock[0] += 0.25
        (directory / "result.json").write_text(json.dumps(result))
        return result

    monkeypatch.setattr(replay, "run_case", run)
    return calls


def test_baseline_cuts_continuations_cohorts_and_resume(tmp_path, experiment_inputs, host):
    root = init(tmp_path, experiment_inputs)
    first = replay.run_experiment(root, max_trials=4)
    assert first["baseline_frames"] == 4
    assert first["completed_trials"] == 4  # one cut's four runs (deepeel's 4 per item)
    assert first["queue_finished"] is False and first["snapshots_queued"] == 0
    assert first["checkpoint_continuations_checked"]
    # Baseline plus two checked continuations, then one stagnant chunk per trial.
    assert len(host) == 7
    trials = [replay.read_json(path) for path in sorted((root / "receipts").glob("trial-*.json"))
              if "." not in path.stem]
    assert len(trials) == 4
    assert {value["cohort"] for value in trials} == set(replay.COHORTS)
    assert all(value["stop_reason"] == "stagnation" and value["frames"] == 2 for value in trials)
    # The baseline is shorter than the stagnation threshold; it is still kept
    # and reported, never treated as a failure.
    stagnation = replay.read_json(root / "receipts/baseline.stagnation.json")
    assert stagnation["status"] == "too_short" and first["baseline_status"] == "too_short"
    assert [row["to"] for row in stagnation["segments"]] == [2, 4]
    assert first["sync"] == "not_checked"
    assert replay.audit_experiment(root)["ok"]
    old_calls = len(host)
    final = replay.run_experiment(root, max_trials=0)
    assert final["completed_trials"] == 4 and len(host) == old_calls


def test_discovery_snapshots_and_requeue_follow_deepeels_queue(tmp_path, experiment_inputs, host, monkeypatch):
    # Only the first cut's random run discovers anything: one new key per
    # chunk. Everything else (baseline, continuations, other trials) is quiet.
    def fake_profile(root, config, run_path):
        return run_path.name

    def fake_keys(name):
        return {name} if name.startswith("trial-00000-random-000-") else set()

    monkeypatch.setattr(replay, "profile_for", fake_profile)
    monkeypatch.setattr(replay, "observed_keys", fake_keys)
    monkeypatch.setattr(replay, "write_gap_report", lambda *args: None)
    root = init(tmp_path, experiment_inputs, deep_min_keys=1, again_min_keys=1, max_plays=2)
    result = replay.run_experiment(root)
    trials = {path.stem: replay.read_json(path) for path in (root / "receipts").glob("trial-*.json")
              if "." not in path.stem}
    first = trials["trial-00000-random-000"]
    # Never quiet, so it runs to the 6-frame cap: three chunks, three snapshots.
    assert first["stop_reason"] == "max_frames" and first["new_observation_keys"] == 3
    assert [snap["frame"] for snap in first["snapshots"]] == [2, 4, 6]
    # Cuts 0-2 are items 0-2; the snapshots become items 3-5 in order, each
    # seeded from that chunk's real end state.
    assert {name for name in trials if name.startswith(("trial-00003-", "trial-00004-", "trial-00005-"))} == {
        trial_name for item in (3, 4, 5) for trial_name in
        (f"trial-{item:05d}-{cohort}-000" for cohort in replay.COHORTS)}
    assert trials["trial-00003-random-000"]["origin"] == "trial-00000-random-000"
    # Item 0 found keys, so it is played once more with fresh seeds (pass 1, max_plays 2).
    again = trials["trial-00000-p01-random-000"]
    assert again["pass"] == 1 and again["random_seed"] != first["random_seed"]
    assert "trial-00000-p02-random-000" not in trials
    assert result["queue_finished"] and result["completed_trials"] == len(trials) == 28
    assert result["snapshots_queued"] == 3 and result["requeued_trials"] == 4
    # The audit rebuilds the same queue from receipts alone, and a resume
    # launches nothing new.
    calls = len(host)
    assert replay.audit_experiment(root)["ok"]
    assert replay.run_experiment(root)["completed_trials"] == 28 and len(host) == calls


def test_post_movie_run_idles_from_the_movie_end_then_seeds_the_queue(tmp_path, experiment_inputs, host,
                                                                       monkeypatch):
    # deepeel: from the movie's end state, no input, at least POST_MIN frames,
    # then stop after POST_STALL with nothing new. Here its first two chunks
    # find something, so it stops at 4 + 2 quiet frames = 6.
    monkeypatch.setattr(replay, "profile_for", lambda root, config, run_path: run_path.name)
    monkeypatch.setattr(replay, "observed_keys",
                        lambda name: {name} if name in ("post-movie-00000", "post-movie-00001") else set())
    monkeypatch.setattr(replay, "write_gap_report", lambda *args: None)
    root = init(tmp_path, experiment_inputs, deep_min_keys=1, again_min_keys=0,
                post_min_frames=4, post_stall_frames=2, post_max_frames=20,
                idle_snapshots=True)  # opted in: their snapshots join the queue
    assert replay.run_experiment(root, max_trials=0)["post_movie"] == "not_run"
    result = replay.run_experiment(root, max_trials=4)
    post = replay.read_json(root / "receipts/post-movie.json")
    assert post["cohort"] == "post_movie" and post["seed_frame"] == 4  # the baseline's last frame
    assert post["stop_reason"] == "stagnation" and post["frames"] == 6
    assert [snap["frame"] for snap in post["snapshots"]] == [6, 8]
    assert result["post_movie"]["snapshots"] == 2
    # It starts from the baseline's final checkpoint and holds every pad released.
    first_chunk = host[3]
    assert first_chunk["copies"] and (root / "inputs/post-movie-00000.txt").read_text().splitlines()[1:] == [
        "1 1:-", "3 1:-"]
    # Cuts 0-2 are items 0-2; the post-movie snapshots follow as items 3-4.
    assert replay.run_experiment(root)["queue_finished"]
    names = {path.stem for path in (root / "receipts").glob("trial-*.json") if "." not in path.stem}
    assert {f"trial-00003-{cohort}-000" for cohort in replay.COHORTS} <= names
    assert replay.read_json(root / "receipts/trial-00004-random-000.json")["origin"] == "post-movie"
    assert replay.audit_experiment(root)["ok"]
    # A shortened baseline has no movie end, so no post-movie run.
    short = tmp_path / "short"
    rom, host_path, recording = experiment_inputs
    replay.initialize(short, recording, rom, host_path, baseline_frames=2, checkpoint_frames=2,
                      trials_per_cohort=1, chunk_frames=2, min_frames=2, stagnation_frames=2, max_frames=2,
                      hold_frames=1, post_min_frames=4, post_stall_frames=2, post_max_frames=20)
    assert replay.run_experiment(short, max_trials=1)["post_movie"] == "not_run"


def test_boot_attract_idles_from_power_on_before_the_post_movie_run(tmp_path, experiment_inputs, host,
                                                                   monkeypatch):
    # deepeel's attract mode: from power-on, no input, at least BOOT_MIN
    # frames, then stop after BOOT_STALL with nothing new. Its first chunk
    # finds something, so it stops at 4 frames; its snapshot joins the queue
    # after the cuts and before the post-movie run's snapshots.
    found = ("boot-attract-00000", "post-movie-00000")
    monkeypatch.setattr(replay, "profile_for", lambda root, config, run_path: run_path.name)
    monkeypatch.setattr(replay, "observed_keys", lambda name: {name} if name in found else set())
    monkeypatch.setattr(replay, "write_gap_report", lambda *args: None)
    root = init(tmp_path, experiment_inputs, deep_min_keys=1, again_min_keys=0,
                boot_min_frames=4, boot_stall_frames=2, boot_max_frames=20,
                post_min_frames=2, post_stall_frames=2, post_max_frames=20, idle_snapshots=True)
    held = replay.run_experiment(root, max_trials=0)
    assert held["boot_attract"] == "not_run" and held["post_movie"] == "not_run"
    result = replay.run_experiment(root)
    boot = replay.read_json(root / "receipts/boot-attract.json")
    assert boot["cohort"] == "boot_attract" and boot["seed_frame"] == 0
    assert boot["stop_reason"] == "stagnation" and boot["frames"] == 4
    assert [snap["frame"] for snap in boot["snapshots"]] == [2]
    assert result["boot_attract"]["snapshots"] == 1 and result["post_movie"]["snapshots"] == 1
    # Seeded from the power-on checkpoint, every pad released; it runs first.
    assert host[3]["route"] == "boot-attract-00000"
    assert (root / "inputs/boot-attract-00000.txt").read_text().splitlines()[1:] == ["1 1:-", "3 1:-"]
    assert replay.read_json(root / "receipts/trial-00003-random-000.json")["origin"] == "boot-attract"
    assert replay.read_json(root / "receipts/trial-00004-random-000.json")["origin"] == "post-movie"
    assert result["queue_finished"] and replay.audit_experiment(root)["ok"]
    # It needs no movie end, so a shortened baseline still has one.
    short = tmp_path / "short"
    rom, host_path, recording = experiment_inputs
    replay.initialize(short, recording, rom, host_path, baseline_frames=2, checkpoint_frames=2,
                      chunk_frames=2, min_frames=2, stagnation_frames=2, max_frames=2, hold_frames=1,
                      boot_min_frames=2, boot_stall_frames=2, boot_max_frames=4, post_min_frames=2, post_max_frames=20)
    shortened = replay.run_experiment(short, max_trials=1)
    assert shortened["boot_attract"] != "not_run" and shortened["post_movie"] == "not_run"


def test_idle_snapshots_stay_out_of_the_queue_unless_opted_in():
    # deepeel 10c1c01: the no-input runs feed coverage only. Experiments made
    # before the limit existed keep queuing them.
    idle = [{"name": "boot-attract", "snapshots": [{"frame": 50, "artifact": {"path": "snap"}, "found": 9}]}]
    for limits, queued in (({"idle_snapshots": False}, False), ({"idle_snapshots": True}, True), ({}, True)):
        # Two cuts; the weighted schedule adds three power-on pad items.
        for config, items in ((schedule_config(**limits), 5),
                              ({"limits": {"trials_per_cohort": 1, **limits}, "random_seed": 1}, 2)):
            order = drive(config, cut_list(2), lambda name: (0, []), idle=idle)
            assert len({name.split("-")[1] for name in order}) == items + queued, config


def drive(config, baseline, found, scores=None, idle=()):
    """Walk the queue with fake trials; found(name) gives (keys, snapshots)."""
    walk = replay.campaign(config, baseline, idle, scores or {})
    order = []
    try:
        name, item, cohort = next(walk)
        while True:
            order.append(name)
            keys, snapshots = found(name)
            name, item, cohort = walk.send({"new_observation_keys": keys, "process_seconds": 1.0,
                                            "snapshots": snapshots})
    except StopIteration:
        return order


def tasks(order):
    """Collapse four-run tasks to (item part of the name, technique)."""
    return [(name.split("-")[1], "splice" if "recorded_segments" in name else "random")
            for name in order[::4]]


def schedule_config(**limits):
    return {"limits": {"schedule": "deepeel", "again_min_keys": 0, "max_plays": 1, **limits},
            "random_seed": 1}


def cut_list(count):
    return {"checkpoints": [{"frame": 100 * index, "artifact": {"path": f"cut{index}"}}
                            for index in range(count)]}


def test_weighted_schedule_runs_random_and_splice_tasks_by_yield():
    # Splices find keys, pads find none: after the first tie (broken toward the
    # pad task, as deepeel's kind order), splices win every pick except one
    # start in eight, which goes to the technique served least.
    order = drive(schedule_config(), cut_list(10), lambda name: (10 if "recorded" in name else 0, []))
    # Each task is four runs: pads are two no-Start (one also no-Select) and
    # two plain; splices are four movie-segment runs.
    assert order[:8] == ["trial-00000-random_no_menu-000", "trial-00000-random_no_start-000",
                         "trial-00000-random-000", "trial-00000-random-001"] + [
                        f"trial-00000-recorded_segments-{index:03d}" for index in range(4)]
    picks = [technique for _, technique in tasks(order)]
    assert picks[:8] == ["random"] + ["splice"] * 6 + ["random"]  # the floor at the eighth start
    assert picks[8:15] == ["splice"] * 4 + ["random"] * 3  # splices run out
    # 10 cuts x 2 tasks, plus three more power-on pad tasks.
    assert len(picks) == 23 and picks.count("random") == 13


def test_weighted_schedule_scores_snapshots_and_requeues_by_task():
    # A snapshot whose chunk found a lot outranks quiet cuts of the same kind.
    # Item 0's pad task finds 64 keys and leaves a high-scoring snapshot; it is
    # played again (pass 1) alone, without its splice task.
    def found(name):
        if name == "trial-00000-random_no_menu-000":
            return 64, [{"frame": 30, "artifact": {"path": "snap"}, "found": 5000}]
        return 0, []
    order = drive(schedule_config(again_min_keys=64, max_plays=2), cut_list(3), found)
    picks = tasks(order)
    assert picks[0] == ("00000", "random")
    snapshot_first = next(index for index, pick in enumerate(picks) if pick[0] == "00006")
    cuts_later = [index for index, pick in enumerate(picks) if pick[0] in ("00001", "00002")]
    assert snapshot_first < min(cuts_later)
    assert "trial-00000-p01-random_no_menu-000" in order
    assert not any(name.startswith("trial-00000-p01-recorded") for name in order)
    # Cut scores (keys the movie found up to the cut) rank cuts the same way.
    scored = tasks(drive(schedule_config(), cut_list(3), lambda name: (0, []), {200: 4000}))
    assert scored[0] == ("00002", "random") and scored[1] == ("00002", "splice")


def test_weighted_schedule_corrects_by_neighbourhood():
    # A neighbourhood (REGION_FRAMES of game) that gave less than expected is
    # discounted: once cut 0's pads come back empty, the next splice is cut 1's
    # (30 s further in), although cut 0's splice has the earlier tie-break key.
    cuts = {"checkpoints": [{"frame": 1800 * index, "artifact": {"path": f"cut{index}"}}
                            for index in range(2)]}
    picks = tasks(drive(schedule_config(), cuts, lambda name: (0, [])))
    assert picks[:2] == [("00000", "random"), ("00001", "splice")]
    same_region = {"checkpoints": [{"frame": 100 * index, "artifact": {"path": f"cut{index}"}}
                                   for index in range(2)]}
    assert tasks(drive(schedule_config(), same_region, lambda name: (0, [])))[1] == ("00000", "splice")


def test_weighted_schedule_runs_end_to_end_and_audits(tmp_path, experiment_inputs, host, monkeypatch):
    monkeypatch.setattr(replay, "profile_for", lambda root, config, run_path: run_path.name)
    monkeypatch.setattr(replay, "observed_keys",
                        lambda name: {name} if "recorded_segments" in name else set())
    monkeypatch.setattr(replay, "write_gap_report", lambda *args: None)
    root = init(tmp_path, experiment_inputs, schedule="deepeel", deep_min_keys=0, again_min_keys=0)
    result = replay.run_experiment(root)
    # Three cuts x (pads + splices) plus three more power-on pad tasks.
    assert result["queue_finished"] and result["completed_trials"] == 36
    assert result["schedule"] == "deepeel" and result["trials_by_cohort"]["recorded_segments"] == 12
    assert result["keys_by_cohort"]["recorded_segments"] == 36 and result["keys_by_cohort"]["random"] == 0
    routes = [case["route"].rsplit("-", 1)[0] for case in host if case["route"].startswith("trial-")]
    started = list(dict.fromkeys(routes))
    assert started[0] == "trial-00000-random_no_menu-000"
    assert started[4] == "trial-00000-recorded_segments-000"
    calls = len(host)
    assert replay.audit_experiment(root)["ok"]
    assert replay.run_experiment(root)["completed_trials"] == 36 and len(host) == calls


def test_queue_resumes_in_order_after_max_trials(tmp_path, experiment_inputs, host, monkeypatch):
    monkeypatch.setattr(replay, "profile_for", lambda root, config, run_path: run_path.name)
    monkeypatch.setattr(replay, "observed_keys",
                        lambda name: {name} if name.startswith("trial-00000-random-000-") else set())
    monkeypatch.setattr(replay, "write_gap_report", lambda *args: None)
    root = init(tmp_path, experiment_inputs, deep_min_keys=1, again_min_keys=1, max_plays=2)
    assert replay.run_experiment(root, max_trials=13)["completed_trials"] == 13
    assert replay.audit_experiment(root)["ok"]
    assert replay.run_experiment(root)["completed_trials"] == 28
    assert replay.audit_experiment(root)["ok"]


def test_stagnation_report_marks_the_first_quiet_stretch_and_keeps_going():
    limits = dict(baseline_frames=1000, movie_stall_frames=300)
    seg = lambda start, keys: (start, start + 100, set(keys))
    segments = [seg(0, "ab"), seg(100, "c"), seg(200, "c"), seg(300, "a"), seg(400, ""),
                seg(500, "d"), seg(600, ""), seg(700, ""), seg(800, ""), seg(900, "e")]
    report = replay.stagnation_report(limits, segments)
    # Nothing new from frame 200 to 500 is the first 300-frame stretch; the
    # replay still ran on, found "d" and "e", and that coverage is kept.
    assert report["status"] == "stagnation" and report["quiet_from_frame"] == 200
    assert report["last_new_frame"] == 1000 and report["longest_quiet_frames"] == 300
    assert "Probably desynced or incompatible" in report["meaning"]
    assert [row["new_keys"] for row in report["segments"]] == [2, 1, 0, 0, 0, 1, 0, 0, 0, 1]
    long_ok = dict(baseline_frames=1000, movie_stall_frames=400)
    assert replay.stagnation_report(long_ok, segments)["status"] == "ok"
    # A quiet tail cut short by the end of the movie stays "ok" but is named.
    tail = [seg(0, "a"), seg(100, "b")] + [seg(200 + 100 * n, "") for n in range(8)]
    report = replay.stagnation_report(dict(baseline_frames=1000, movie_stall_frames=1000), tail)
    assert report["status"] == "ok" and report["quiet_at_end_frames"] == 800
    assert "The last 800 frames found nothing new." in report["meaning"]
    assert replay.stagnation_report(limits, [])["status"] == "not_measured"


def test_vblank_edge_chunks_carry_the_next_row(tmp_path, experiment_inputs, host):
    rom, host_path, recording = experiment_inputs
    root = tmp_path / "experiment"
    replay.initialize(root, recording, rom, host_path, host_kind="desktop", input_boundary="vblank-edge",
                      baseline_frames=2, checkpoint_frames=2, trials_per_cohort=1, chunk_frames=2,
                      min_frames=2, stagnation_frames=2, max_frames=2, hold_frames=1, schedule="cohorts")
    replay.run_experiment(root, max_trials=1)
    assert host[0]["env"]["SNESRECOMP_TAS_INPUT_BOUNDARY"] == "vblank-edge"
    # The 2-frame baseline script also carries frame 3's row (the recording's
    # 128 = Right), which the last field edge installs; the host stops at 2.
    baseline = (root / "inputs/baseline.txt").read_text().splitlines()
    assert "3 1:RIGHT" in baseline and "4 1:-" in baseline
    args = host[0]["command"]
    assert args[args.index("--exit-at-frame") + 1] == "2"
    trial = (root / "inputs/trial-00000-random-000-00000.txt").read_text().splitlines()
    assert trial[-1].startswith("4 ")  # two frames plus one lookahead row, then release
    assert replay.audit_experiment(root)["ok"]
    with pytest.raises(ValueError):
        replay.initialize(tmp_path / "y", recording, rom, host_path, input_boundary="vblank-edge")


def test_sync_reference_is_optional_and_needs_the_desktop_host(tmp_path, experiment_inputs):
    rom, host, recording = experiment_inputs
    reference = tmp_path / "reference-nmi.csv"
    reference.write_text("2,8000,100\n3,8000,200\n")
    with pytest.raises(ValueError):
        replay.initialize(tmp_path / "x", recording, rom, host, sync_reference=reference)


def test_sync_report_qualifies_without_gating(tmp_path, experiment_inputs, host):
    rom, host_path, recording = experiment_inputs
    reference = tmp_path / "reference-nmi.csv"
    reference.write_text("2,008000,100\n3,008000,200\n")
    root = tmp_path / "experiment"
    replay.initialize(root, recording, rom, host_path, host_kind="desktop", checkpoint_frames=2,
                      trials_per_cohort=1, chunk_frames=2, min_frames=2, stagnation_frames=2,
                      max_frames=6, hold_frames=1, sync_reference=reference)
    result = replay.run_experiment(root, max_trials=0)
    # The fixture host writes no NMI trace: reported, and discovery carries on.
    assert result["sync"] == "no_trace"
    assert host[0]["env"]["SNESRECOMP_NMI_PC_TRACE"] == "{run}/nmipc.csv"
    assert "SNESRECOMP_NMI_PC_TRACE" not in host[1]["env"]
    config = replay.read_json(root / "experiment.json")
    trace = root / "runs/baseline/nmipc.csv"
    trace.write_text("1,008000,100\n2,008000,201\n")
    report = replay.sync_report(root, config)
    assert report["status"] == "diverged" and report["first_divergence_nmi"] == 1
    trace.write_text("1,008000,100\n2,008000,200\n")
    assert replay.sync_report(root, config)["status"] == "synced"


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
    with pytest.raises(RuntimeError, match="Interrupted|Incomplete launch"):
        replay.run_experiment(root, max_trials=1)
    with pytest.raises(RuntimeError, match="Incomplete launch"):
        replay.audit_experiment(root)


@pytest.mark.parametrize("field,value", [("chunks", []), ("frames", 999999), ("new_observation_keys", 999999)])
def test_trial_summary_is_rederived_from_original_raw_runs(tmp_path, experiment_inputs, host, field, value):
    root = init(tmp_path, experiment_inputs)
    replay.run_experiment(root, max_trials=1)
    path = root / "receipts/trial-00000-random-000.json"
    data = replay.read_json(path)
    data[field] = value
    path.write_text(json.dumps(data))
    for check in (replay.audit_experiment, lambda root: replay.run_experiment(root, max_trials=0)):
        with pytest.raises(ValueError, match="omits/reorders|summary differs"):
            check(root)


def test_cost_capture_requires_an_explicit_complete_checkpoint(tmp_path, experiment_inputs, host):
    root = init(tmp_path, experiment_inputs)
    replay.run_experiment(root, max_trials=0)
    path = root / "runs/baseline/coverage.json"
    data = replay.read_json(path)
    data["checkpoint_complete"] = False
    path.write_text(json.dumps(data))
    config, _ = replay.open_experiment(root)
    with pytest.raises(ValueError, match="complete original"):
        replay.profile_for(root, config, path.parent)


def test_original_baseline_cannot_be_reinterpreted_under_changed_limits(tmp_path, experiment_inputs, host):
    root = init(tmp_path, experiment_inputs)
    replay.run_experiment(root, max_trials=0)
    config_path = root / "experiment.json"
    config = replay.read_json(config_path)
    config["limits"].update(baseline_frames=1, checkpoint_frames=99)
    config_path.write_text(json.dumps(config))
    with pytest.raises(ValueError, match="configuration changed"):
        replay.audit_experiment(root)
    with pytest.raises(ValueError, match="configuration changed"):
        replay.run_experiment(root, max_trials=0)


def test_tas_does_not_inherit_other_runtime_or_title_overrides(tmp_path, experiment_inputs, host, monkeypatch):
    monkeypatch.setenv("SNES_MULTITAP", "both")
    monkeypatch.setenv("LUA_PORT", "9999")
    monkeypatch.setenv("SMW_SKIP_INTRO", "1")
    monkeypatch.setenv("SNESRECOMP_FORCE_FLOOR", "1")
    root = init(tmp_path, experiment_inputs)
    replay.run_experiment(root, max_trials=0)
    for case in host:
        assert case["environment_allowlist"] == []
        assert not {"SNES_MULTITAP", "LUA_PORT", "SMW_SKIP_INTRO", "SNESRECOMP_FORCE_FLOOR"} & case["env"].keys()


def test_cli_run_resume_and_audit_options(tmp_path, experiment_inputs, host):
    rom, host_path, recording = experiment_inputs
    root = tmp_path / "cli-experiment"
    assert replay.main(["run", str(recording), str(root), "--rom", str(rom), "--host", str(host_path),
                        "--checkpoint-frames", "2", "--max-trials", "0",
                        "--host-arg=--no-render", "--dependency", str(host_path)]) == 0
    config = replay.read_json(root / "experiment.json")
    assert config["host_args"] == ["--no-render"]
    assert len(config["dependencies"]) == 1
    assert replay.main(["audit", str(root)]) == 0
    assert replay.main(["resume", str(root), "--max-trials", "0"]) == 0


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


def test_full_bk2_controller_on_actual_65816_reference(tmp_path):
    from tools.tas_inputs import import_bk2
    from tests.tas_fixture import make_tas_fixture
    configured = os.environ.get("SNESRECOMP_TAS_REFERENCE_HOST")
    if not configured:
        pytest.skip("set SNESRECOMP_TAS_REFERENCE_HOST to the freshly built reference")
    host_path = Path(configured).resolve()
    rom = tmp_path / "authored.sfc"
    pcs = make_tas_fixture(rom)
    movie = tmp_path / "authored.bk2"
    # Independent foreign-column order: the B key is column 9, while its
    # runner mask is bit zero. Importing bytes must not confuse those orders.
    names = ("Up", "Down", "Left", "Right", "Select", "Start", "Y", "X", "B", "A", "L", "R")
    log_key = "LogKey:#Reset|Power|#" + "|".join("P1 " + name for name in names) + "|"
    rows = ["|..|........B...|"] * 2 + ["|..|............|"] * 4
    with zipfile.ZipFile(movie, "w", zipfile.ZIP_DEFLATED) as archive:
        archive.writestr("Header.txt", "MovieVersion BizHawk v2.0\nPlatform SNES\nSHA1 " +
                         hashlib.sha1(rom.read_bytes()).hexdigest() + "\n")
        archive.writestr("Input Log.txt", "[Input]\n" + log_key + "\n" + "\n".join(rows) + "\n[/Input]\n")
    recording = tmp_path / "recording.json"
    write_recording(import_bk2(movie, rom), recording)
    root = tmp_path / "real-experiment"
    replay.initialize(root, recording, rom, host_path, checkpoint_frames=3,
                      trials_per_cohort=1, chunk_frames=2, min_frames=2,
                      stagnation_frames=2, max_frames=4, hold_frames=1)
    result = replay.run_experiment(root)
    assert result["completed_trials"] == result["total_trials"] == 9
    assert result["checkpoint_continuations_checked"]
    assert replay.audit_experiment(root)["validated_runs"] >= 12
    baseline = replay.read_json(root / "runs/baseline/coverage.json")
    hits = {int(row["target_pc24"], 0): row["interpreted_instructions"] for row in baseline["costs"]}
    assert hits[pcs["counter_pc"]] == 6 and hits[pcs["button_pc"]] == 2
    assert (root / "runs/baseline/frames/frame_000006.png").is_file()
    assert replay.run_experiment(root, max_trials=0) == result


def test_actual_exploration_discovers_code_absent_from_baseline(tmp_path):
    from tests.tas_fixture import make_tas_fixture
    configured = os.environ.get("SNESRECOMP_TAS_REFERENCE_HOST")
    if not configured:
        pytest.skip("set SNESRECOMP_TAS_REFERENCE_HOST to the freshly built reference")
    rom = tmp_path / "authored.sfc"
    pcs = make_tas_fixture(rom)
    recording = tmp_path / "released.json"
    write_recording(make_recording(rom, [{"frames": 2, "masks": [0]}]), recording)
    root = tmp_path / "novelty-experiment"
    replay.initialize(root, recording, rom, Path(configured), checkpoint_frames=2,
                      trials_per_cohort=1, chunk_frames=2, min_frames=2,
                      stagnation_frames=2, max_frames=4, hold_frames=1)
    result = replay.run_experiment(root)
    baseline = replay.read_json(root / "runs/baseline/coverage.json")
    assert pcs["button_pc"] not in {int(row["target_pc24"], 0) for row in baseline["costs"]}
    discovered = []
    for path in (root / "runs").glob("trial-*/coverage.json"):
        for row in replay.read_json(path)["costs"]:
            if int(row["target_pc24"], 0) == pcs["button_pc"]:
                discovered.append(row["interpreted_instructions"])
    assert sum(discovered) > 0
    assert result["observation_keys"] > result["baseline_keys"]
    assert replay.audit_experiment(root)["ok"]
