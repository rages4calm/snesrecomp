"""Checkpoint admission plus actual authored-ROM reference continuations."""
import hashlib
import json
import os
from pathlib import Path
import shutil
import subprocess

import pytest

from tests.tas_fixture import make_tas_fixture

ROOT = Path(__file__).resolve().parents[1]


@pytest.fixture(scope="module")
def session_exe(tmp_path_factory):
    compiler = os.environ.get("CC") or shutil.which("gcc") or shutil.which("clang")
    if not compiler:
        pytest.skip("C compiler unavailable")
    directory = tmp_path_factory.mktemp("tas-session")
    driver = directory / "driver.c"
    driver.write_text(r'''
#include "tas_session.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <assert.h>
static unsigned saves;
static bool save(const char *path) {
  if (getenv("REFUSE_SAVE")) return false;
  FILE *f = fopen(path, "wb");
  if (!f) return false;
  fprintf(f, "%u", saves++);
  return fclose(f) == 0;
}
int main(int argc, char **argv) {
  /* Independent expected policy cases outside a session. */
  assert(snes_tas_pad_policy(0x00f0) == 0);
  assert(snes_tas_pad_policy(0xffff) == 0x0f0f);
  assert(snes_tas_pad_policy(0x0025) == 0x0025);
  assert(snes_tas_pad_policy(0x0080) == 0x0080);
  if (!snes_tas_begin(5, save)) {snes_tas_finish(0, false); return 2;}
  if (snes_tas_requested()) {
    assert(snes_tas_active());
    /* Every digital state, including both opposite-direction pairs, crosses
     * the actual compiled input policy unchanged after TAS admission. */
    for (unsigned mask = 0; mask <= 0xfff; ++mask)
      assert(snes_tas_pad_policy((uint16_t)mask) == mask);
    assert(snes_tas_pad_policy(0xffff) == 0xfff);
  } else assert(!snes_tas_active());
  unsigned stop = argc == 2 ? (unsigned)atoi(argv[1]) : 5;
  for (unsigned frame = 1; frame <= stop; ++frame)
    if (!snes_tas_frame(frame)) {snes_tas_finish(frame, false); return 2;}
  bool success = snes_tas_finish(stop, true);
  assert(!snes_tas_active());
  assert(snes_tas_pad_policy(0x00f0) == 0);
  return success ? 0 : 3;
}
''', encoding="utf-8")
    exe = directory / "session.exe"
    subprocess.run([compiler, "-std=c11", "-Wall", "-Wextra", "-Werror", "-I",
                    str(ROOT / "runner/src"), str(driver),
                    str(ROOT / "runner/src/tas_session.c"), "-o", str(exe)], check=True)
    return exe


def environment(directory):
    env = {key: value for key, value in os.environ.items() if not key.startswith("SNESRECOMP_")}
    env.update(SNESRECOMP_TAS_DIR=str(directory), SNESRECOMP_TAS_CHECKPOINT_EVERY="2")
    return env


def test_initial_periodic_final_and_existing_evidence(session_exe, tmp_path):
    env = environment(tmp_path)
    subprocess.run([session_exe], env=env, check=True)
    report = json.loads((tmp_path / "tas-session.json").read_text())
    assert report == {"schema": "snesrecomp tas session v1", "completed_frames": 5,
                      "requested_frames": 5, "success": True,
                      "input_boundary": "host-frame",
                      "checkpoints": [{"frame": frame, "path": f"checkpoint_{frame:09d}.sav"}
                                      for frame in (0, 2, 4, 5)]}
    previous = {path.name: path.read_bytes() for path in tmp_path.iterdir()}
    assert subprocess.run([session_exe], env=env).returncode != 0
    assert previous == {path.name: path.read_bytes() for path in tmp_path.iterdir()}


@pytest.mark.parametrize("mode", ["short", "failed_save", "invalid_interval"])
def test_failed_work_never_becomes_success(session_exe, tmp_path, mode):
    env = environment(tmp_path)
    if mode == "failed_save":
        env["REFUSE_SAVE"] = "1"
    elif mode == "invalid_interval":
        env["SNESRECOMP_TAS_CHECKPOINT_EVERY"] = "2garbage"
    args = [str(session_exe)] + (["3"] if mode == "short" else [])
    assert subprocess.run(args, env=env).returncode != 0
    report = json.loads((tmp_path / "tas-session.json").read_text())
    assert report["success"] is False
    assert all(cut["frame"] != 5 for cut in report["checkpoints"])


def test_session_is_opt_in(session_exe, tmp_path):
    env = environment(tmp_path)
    del env["SNESRECOMP_TAS_DIR"]
    subprocess.run([session_exe], env=env, check=True)
    assert not list(tmp_path.iterdir())


@pytest.fixture(scope="module")
def reference_host():
    path = os.environ.get("SNESRECOMP_TAS_REFERENCE_HOST")
    if not path:
        pytest.skip("set SNESRECOMP_TAS_REFERENCE_HOST to the freshly built smw_cosim_ref")
    path = Path(path).resolve()
    assert path.is_file()
    return path


def run_reference(exe, directory, rom, frames, script, seed=None, interval=0):
    directory.mkdir()
    (directory / "input.txt").write_text(script, encoding="ascii")
    env = environment(directory)
    env.update(SNESRECOMP_TAS_CHECKPOINT_EVERY=str(interval), SNESRECOMP_TIER2_CAPTURE="1",
               SNESRECOMP_TIER2_MANIFEST=str(directory / "coverage.json"),
               SNESRECOMP_TIER2_JOURNAL=str(directory / "coverage.jsonl"))
    command = [str(exe), str(rom), "--exit-at-frame", str(frames),
               "--input-script", str(directory / "input.txt"),
               "--capture-out", str(directory / "frames"), "--capture-size", "256x224",
               "--capture-from", str(frames), "--capture-to", str(frames)]
    if seed:
        command += ["--load-state", str(seed)]
    result = subprocess.run(command, env=env, capture_output=True, timeout=20)
    (directory / "run.log").write_bytes(result.stdout + result.stderr)
    return result


def test_authored_rom_retirement_inputs_repeat_and_continuation(reference_host, tmp_path):
    rom = tmp_path / "authored.sfc"
    pcs = make_tas_fixture(rom)
    baseline = tmp_path / "baseline"
    assert run_reference(reference_host, baseline, rom, 6, "1 1:B\n3 1:-\n", interval=3).returncode == 0
    report = json.loads((baseline / "tas-session.json").read_text())
    assert report["completed_frames"] == 6 and report["success"]
    assert [cut["frame"] for cut in report["checkpoints"]] == [0, 3, 6]
    coverage = json.loads((baseline / "coverage.json").read_text())
    assert coverage["identity"]["rom_sha256"] == hashlib.sha256(rom.read_bytes()).hexdigest()
    assert coverage["capture_scope"] == "instruction_costs_only"
    hits = {int(row["target_pc24"], 0): row["interpreted_instructions"] for row in coverage["costs"]}
    assert hits[pcs["counter_pc"]] == 6
    assert hits[pcs["button_pc"]] == 2
    repeat = tmp_path / "repeat"
    assert run_reference(reference_host, repeat, rom, 6, "1 1:B\n3 1:-\n").returncode == 0
    final = (baseline / "checkpoint_000000006.sav").read_bytes()
    assert final == (repeat / "checkpoint_000000006.sav").read_bytes()
    suffix = tmp_path / "suffix"
    assert run_reference(reference_host, suffix, rom, 3, "1 1:-\n",
                         baseline / "checkpoint_000000003.sav").returncode == 0
    assert final == (suffix / "checkpoint_000000003.sav").read_bytes()
    suffix_coverage = json.loads((suffix / "coverage.json").read_text())
    suffix_hits = {int(row["target_pc24"], 0): row["interpreted_instructions"]
                   for row in suffix_coverage["costs"]}
    assert suffix_hits[pcs["counter_pc"]] == 3
    assert pcs["button_pc"] not in suffix_hits
    assert (baseline / "frames/frame_000006.png").read_bytes() == (suffix / "frames/frame_000003.png").read_bytes()


def test_reference_refuses_foreign_and_wrong_rom_states(reference_host, tmp_path):
    rom = tmp_path / "authored.sfc"
    make_tas_fixture(rom)
    seed_dir = tmp_path / "seed"
    assert run_reference(reference_host, seed_dir, rom, 2, "1 1:-\n").returncode == 0
    state = seed_dir / "checkpoint_000000002.sav"
    modified = bytearray(state.read_bytes())
    for name, index in (("foreign", 0), ("wrong_rom", 12), ("truncated", None)):
        candidate = tmp_path / f"{name}.sav"
        data = bytearray(modified)
        if index is None:
            del data[-20:]
        else:
            data[index] ^= 1
        candidate.write_bytes(data)
        out = tmp_path / name
        result = run_reference(reference_host, out, rom, 2, "1 1:-\n", candidate)
        assert result.returncode != 0
        assert not (out / "tas-session.json").exists()


def test_reference_continuation_preserves_live_vram_upload_ports(reference_host, tmp_path):
    rom = tmp_path / "stream.sfc"
    make_tas_fixture(rom, vram_stream=True)
    baseline = tmp_path / "baseline-stream"
    assert run_reference(reference_host, baseline, rom, 6, "1 1:-\n", interval=3).returncode == 0
    suffix = tmp_path / "suffix-stream"
    assert run_reference(reference_host, suffix, rom, 3, "1 1:-\n",
                         baseline / "checkpoint_000000003.sav").returncode == 0
    final = (baseline / "checkpoint_000000006.sav").read_bytes()
    assert final == (suffix / "checkpoint_000000003.sav").read_bytes()
    # Independently expected guest writes: $2118/$2119 publish A5:counter
    # words starting at VRAM word $0010, incrementing on the high write.
    # PPU0 describes 0x40 register bytes then CGRAM/OAM/highOAM/VRAM.
    marker = b"PPU0" + (0x40 + 0x10420).to_bytes(4, "little")
    assert final.count(marker) == 1
    vram = final.index(marker) + 8 + 0x40 + 0x420
    words = [int.from_bytes(final[vram + 2 * address:vram + 2 * address + 2], "little")
             for address in range(0x10, 0x17)]
    assert words == [0xA501, 0xA502, 0xA503, 0xA504, 0xA505, 0xA506, 0]
    # Old reference snapshots omitted these ports; changing the version tag
    # cannot supply the missing historical cursor/latches.
    old = bytearray((baseline / "checkpoint_000000003.sav").read_bytes())
    old[4:8] = (1).to_bytes(4, "little")
    path = tmp_path / "old-incomplete-reference.sav"
    path.write_bytes(old)
    result = run_reference(reference_host, tmp_path / "old-refused", rom, 3, "1 1:-\n", path)
    assert result.returncode != 0


@pytest.mark.parametrize("mode,expected", [("host-frame", "host-frame"),
                                           ("vblank-edge", "vblank-edge")])
def test_input_boundary_is_acknowledged(session_exe, tmp_path, mode, expected):
    env = environment(tmp_path)
    env["SNESRECOMP_TAS_INPUT_BOUNDARY"] = mode
    subprocess.run([session_exe], env=env, check=True)
    report = json.loads((tmp_path / "tas-session.json").read_text())
    assert report["success"] is True and report["input_boundary"] == expected


def test_unknown_input_boundary_refuses(session_exe, tmp_path):
    env = environment(tmp_path)
    env["SNESRECOMP_TAS_INPUT_BOUNDARY"] = "vblank_edge"
    assert subprocess.run([session_exe], env=env).returncode != 0
    report = json.loads((tmp_path / "tas-session.json").read_text())
    assert report["success"] is False
